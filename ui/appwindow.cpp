#include "appwindow.h"
#include "pythonparser.h"
#include "global.h"
#include "flowlayout.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QFileDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QComboBox>
#include <QSignalBlocker>
#include <QDateTime>
#include <QCryptographicHash>
#include <QMutex>
#include <QWaitCondition>
#include <QEventLoop>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <QRegularExpression>
#include <QTextStream>
#include <QStatusBar>
#include <QTextBrowser>
#include <QTextDocument>
#include <QPalette>
#include <QTimer>
#include <QImage>
#include <QImageReader>
#include <QBuffer>
#include <QMenu>
#include <QAction>
#include <QHeaderView>
#include <QDirIterator>
#include <QCheckBox>
#include <QDesktopServices>
#include <QPixmap>
#include <QPainter>
#include <QScreen>
#include <future>
#include <algorithm>   // std::reverse（备份版本列表最新的排最上面）
#include <chrono>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qscrollbar.h>
#include <QSlider>
#include <QCloseEvent>

#include <QDialog>
#include <QInputDialog>
#include <functional>          // AiInputEdit 的 onImage / onLocalFile 回调
#include <QLineEdit>
#include <QLabel>
#include <QPlainTextEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QApplication>
#include <QClipboard>
#include <QMimeData>
#include <QUrl>
#include <QVector>
#include <QLocale>
#include <QHash>
#include <QSet>
#include <qshortcut.h>
#include "netmanager.h"
#if QT_VERSION < QT_VERSION_CHECK(6,0,0)
#include <QTextCodec>          // GBK 老站点解码（Qt6 里要额外装 Qt5Compat，这里不做了）
#endif
#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>          // 覆盖文件时降级用 CopyFileW（见 replaceFileByTemp）
#endif
bool g_不审核=false;

bool g_自动审核=false;
static QPointer<AppWindow> g_qqOwner;

std::function<bool(const QString &title, const QString &body, bool *ok)> g_aiAskUser;

// ── 按需文档（get_doc）──────────────────────────────────────────────
// rules + 常用 API 默认拼进系统提示；其余大块（msg+main 模板 / 事件表 / SDK 接口 / 按钮）调 get_doc(p1=xxx) 取。
static QString docRules()
{
    QString s = QStringLiteral(R"QDOC1(注意：插件回复是 md 语法。命令标签写成 [6字]()（QQ 里点一下直接填进输入框），一行别塞太多内容；支持表格（如数独）、# 标题、**加粗** 等。

======= 做事流程
- 先列清单跟用户确认再动手：功能/道具、是否多人、是否显示用户昵称（可能含违禁词）、指令名（尽量短）。
- 代码直接写文件（读写工具），别输出给用户手动复制；没有 main.py 就建，__init__.py 必须有（空的也行）。
- 按功能拆多个 py 文件（UI 这种常改的单独放）；同一轮要写多个文件就一次多调几个写文件工具，省请求次数。
- 写完调 LoadPlugin 载入一次看自检报告；语法用 pycheck（全目录一次扫），逻辑试跑用 run_python。
- 用户说「没反应 / 报错」先 read_log 看日志再改（事件=框架日志，运行=插件 print 与堆栈），别猜。
- 查库数据用 sqlite 工具（.tables / .schema 看结构）；做「开始游戏」「签到」这类公共指令前先 cmd_conflicts 看是否被别的插件占了。
- 指令名一般不用 / 开头（先问用户；模板里的 "/ping" 只是示例）；回复里多写 [指令]() 方便点击；get_plugin_info 的 description 要写清指令（支持 md），普通用户只看这个。

======= 环境与规范
- pybind11，python 3.14.6t 自由线程版 → 全局变量/共享状态要加锁。
- 运行目录是 exe 目录不是插件目录：数据写到 plugin_data/<插件名>/xxx.json（插件名自定）。
- 可能多群/多人同时用：按用户场景定「分群玩」还是「分个人玩」，数据量大用 sqlite 等数据库。
- 第三方库把依赖写进 requirements.txt 再调 pypip 安装。
- 定时器 threading.Timer(5.0, fn)；全局起一个就够，别每个类/用户各建；定时器和全局资源在 on_unload / on_disable 时关掉。
- 优先用同步函数拿返回值（r = api.get_groups_info(appid, gid)）；只有「要先发提醒再继续」或怕堵塞才用异步（async def + await api.xxx_async(...)）；send_msgEx 默认异步不阻塞，别传 wait=True。
- 用户多在手机上看：回复注意排版（短句、分行、列表/表格）。
- 别在思考阶段写代码；能一次测完的检查一次测完。

======= 消息与资源
- 艾特：<@id>，如 "<@"+msg.user+">"。
- 媒体标签：[image,path=本地路径|链接] [audio,path=..] [video,path=..] [file,path=..]；图片还可 ![#24px #24px](本地路径|链接)（#24px=宽高）。
- 画图用 PIL；需要素材可调 draw_image 生成（存进插件目录返回相对路径，别自己编 base64）。
- 可发 LaTeX 做复杂排版/UI。
- 目录里的 qiancao_api.py 是框架接口，需要先开 webhook ws 才能用。

======= 工具速记（细节看各工具自己的说明）
- 别用 cmd 列目录，也别读 ai对话.json（很大的上下文存档）。看结构用 list_files，看内容用 read_file。
- 查资料流程：byss 搜 → llwye 读。标「软404」= 路径不存在，别猜接口；正文太长先 p2 要提取要点、被截断用 p5 续读，别整页塞上下文。
- 要图片素材用 draw_image（存插件目录并回相对路径，别自己编 base64）；制图也可用 PIL。看图/截图用 loadimg 载入后再回答，别凭文件名猜内容。
- 工作笔记 AI笔记.md 不会自动进上下文：开工先 read_file 读它接上次进度；定了方案/踩坑用 write_note 记一行结论，别写流水账。
)QDOC1");
    return s;
}

static QString docMsg()
{
    QString s = QStringLiteral(R"QDOC2(========
消息结构体
当接收到消息事件时，event 对象包含以下字段（均为可读写属性）：
msg.groupid      : 群ID 发送消息无条件使用这个字段 私聊环境也可用传这个参数 包括 频道 和 频道私聊 因为可用让代码同时支持 各种事件来源(字符串)
msg.user         : 发送者标识 32字节hex(字符串)
msg.msgid        : 本条消息的唯一 ID（字符串）
msg.msg          : 消息内容 里面包含[image,name=xxx,url=xxx] 另外还有 语音[audio,name=xx,url=xx] 视频[video,name=xx,url=xx] 文件[file,name=xx,url=xx]等标签 与艾特标签'<@user>' 32字节hex 不需要区分是否艾特了你 取到的必定是其他用户 (字符串)
msg.member_role  : 发送人权限 0群主 1管理员 2群员 (整数)
msg.appid        : 应用/机器人 ID(整数)
msg.user_id      : 用户 ID（整数）小游戏 优先
msg.type         : 事件类型（如群聊、私聊等）0群聊 1判断 2私聊 3判断私聊(整数)
msg.nickname     : 发送者昵称 可能包含违禁词 除非用户要求使用否则别用 (字符串)
msg.nickname2    : 经过审核的昵称 或用户设置的固定昵称 可能是空 (字符串)
msg.guildId      : 频道/服务器 ID（仅频道消息有效）(字符串)
msg.at_you       : 布尔值，是否 @ 了当前机器人 (bool)
msg.raw          : 原始数据（JSON 字符串） (字符串)
msg.callbackid   : 回调 ID（用于匹配异步回调） (字符串)
msg.replyto      : 回复目标消息 ID（若本条为回复消息）  是个标签 使用方式 api.send_msgEx(msg,msg.replyto+回复内容) (字符串)
msg.groupname    : 群昵称
msg.user2        : 目前已知 用于群聊申请加群时 邀请人 (字符串)
msg.extra        : 附加内容已知是 用户申请加群是 附加的内容 个是 问题:xxx\n答案：xxx 如果是邀请可能是空
msg.bot_is_admin : 机器人是否为当前群管理员 (bool)
msg.admin_role   : 0无权限 1机器人创建者(只针对当前机器人有管理权限) 2后台管理(针对所有机器人有管理权限)
)QDOC2");
    return s;
}

static QString docEvents()
{
    QString s = QStringLiteral(R"QDOC3(========================
事件类型 可订阅 可以不用
频道事件：
GUILD_CREATE // 当机器人加入新guild时
GUILD_UPDATE // 当guild资料发生变更时
GUILD_DELETE // 当机器人退出guild时
CHANNEL_CREATE // 当channel被创建时
CHANNEL_UPDATE // 当channel被更新时
CHANNEL_DELETE // 当channel被删除时

GUILD_MEMBER_ADD // 当成员加入时
GUILD_MEMBER_UPDATE  // 当成员资料变更时
GUILD_MEMBER_REMOVE  // 当成员被移除时

FORUM_THREAD_CREATE // 当用户创建主题时
FORUM_THREAD_UPDATE // 当用户更新主题时
FORUM_THREAD_DELETE // 当用户删除主题时
FORUM_POST_CREATE // 当用户创建帖子时
FORUM_POST_DELETE // 当用户删除帖子时
FORUM_REPLY_CREATE  // 当用户回复评论时
FORUM_REPLY_DELETE  // 当用户回复评论时
FORUM_PUBLISH_AUDIT_RESULT  // 当用户发表审核通过时

MESSAGE_CREATE // 发送消息事件，代表频道内的全部消息，而不只是 at 机器人的消息。内容与 AT_MESSAGE_CREATE 相同
MESSAGE_DELETE // 删除（撤回）消息事件

MESSAGE_REACTION_ADD  // 为消息添加表情表态
MESSAGE_REACTION_REMOVE // 为消息删除表情表态

DIRECT_MESSAGE_CREATE // 当收到用户发给机器人的私信消息时
DIRECT_MESSAGE_DELETE // 删除（撤回）消息事件

AT_MESSAGE_CREATE // 当收到@机器人的消息时
PUBLIC_MESSAGE_DELETE // 当频道的消息被删除时

群聊事件：
GROUP_MEMBER_ADD  //用户添加群聊 可以msgid回复
GROUP_MEMBER_REMOVE //有用户退出群 被踢出没事件 仅限本事件 不能回复信息 但是可以用主动 也就是msgid传空 调api.send_msgEx(msg,"xxx") 发送前将msg.msgid 清空即可
GROUP_JOIN_REQUEST //有人申请加群  msg.callbackid 本事件的msgid不能回复信息 可用主动发送消息
C2C_MESSAGE_CREATE  // 用户单聊发消息给机器人时候
FRIEND_ADD  // 用户添加使用机器人
FRIEND_DEL  // 用户删除机器人
C2C_MSG_REJECT  // 用户在机器人资料卡手动关闭"主动消息"推送
C2C_MSG_RECEIVE // 用户在机器人资料卡手动开启"主动消息"推送开关
GROUP_MESSAGE_CREATE //全量事件 无条件接收消息 不需要艾特 开启了全量的群不会收到 GROUP_AT_MESSAGE_CREATE 事件
GROUP_AT_MESSAGE_CREATE // 用户在群里@机器人时收到的消息
GROUP_ADD_ROBOT // 机器人被添加到群聊
GROUP_DEL_ROBOT // 机器人被移出群聊
GROUP_MSG_REJECT  // 群管理员主动在机器人资料页操作关闭通知
GROUP_MSG_RECEIVE // 群管理员主动在机器人资料页操作开启通知

INTERACTION_CREATE // 互动事件创建时 也就是回调
)QDOC3");
    return s;
}

static QString docMain()
{
    QString s = QStringLiteral(R"QDOC4(================
插件主要文件main.py 下面是main.py内容
======
#main.py
#导入模块必须 from . import xxx 如果包含【文件夹】 可以 from .subfolder import xxx 因为进行模块隔离 注意 文件目录 必须 包含 【__init__.py】 文件 空的也行 你作为ai肯定了解这个
api = None

#其他方法的指令测试
#@equals("相等",icase=True) 区分大小写
#@startswith("匹配头部",icase=True)
#@endswith("消息尾部")
#@contains("消息包含") 不区分大小写 因为 icase 默认false
#@regex("正则")
#@event("GROUP_MEMBER_ADD") 订阅事件
"""
#指令 注册 与 get_plugin_info 二选一
@equals("ping")
def ping(msg):
    return "ping 这个指令只是例子 非异步 可以返回" #建议不需要请求api的 全部用这个方法直接返回值

@equals("ping2")
async def ping2(msg): #代码执行期间需要发送消息 或者请求http 使用异步
    # ⚠ async def 的 return 不会被当成回复发出去（框架只把协程扔后台跑，返回值丢弃）→ 要回内容必须自己 await 发
    r = await api.send_messageEx_async(msg, "这条要拿返回值")
    await api.send_messageEx_async(msg, f"发送成功，消息 ID 是: {r.get('id')}，完整响应: {r}")
"""
def set_plugin_path(path):
    """与main.py目录 相当于 {path}main.py 带\或者 /结尾 根据系统而定 如果有与文件同目录 可记录路径"""
    ...

def get_config_list(): #本函数可不写到main.py
    """返回配置面板的控件清单。TODO: 换成你自己的配置项。

    四种控件各给一条示例，按需增删：
        input    单行输入框，default 是初始文本
        checkbox 复选框，default 用 "0" / "1"
        image    图片项，default 给本地路径或 http(s) 链接（面板显示 32×32 缩略图、点开看原图）。
                 平时不回调；点「获取图片」时框架调 set_config_value(id, "") 让插件刷新
                 （插件重新生成 / 换图后返回 ""，框架重建面板重读；返回错误会弹给用户）
        button   按钮，default 留空串，点了就走 set_config_value
                 value 是「面板内容」的 JSON 文本（如 {"demo": "xxx"}）。
                 想只收一组：给按钮和那些项都写同一个 "group"；
                 不写 group 就收整个面板
    """
    return [
        # group="A"：把它归到 A 组
        {"desc": "示例配置", "type": "input", "id": "demo", "default": "xxx", "group": "A"},
        {"desc": "自动发送", "type": "checkbox", "id": "auto_send", "default": "1"},
        {"desc": "二维码", "type": "image", "id": "qr", "default": "C:/path/to/qrcode.png"}, #default 可空 会默认生成按钮 点击后会触发id为qr(自己定义的)的事件 来刷新图片
        # 这个按钮也在 A 组 → 点下去只收 A 组的项（demo），不会带上 auto_send
        {"desc": "保存本组", "type": "button", "id": "save_a", "group": "A"},
        # 这个按钮没写 group → 点下去收整个面板
        {"desc": "立即重载", "type": "button", "id": "reload", "default": ""},
    ]

def set_config_value(id,value): #本函数可不写到main.py
    """配置面板改动 / 按钮被点时框架调这里。两个参数都是字符串：
      id    = get_config_list 里那条的 id
      value = input    → 输入框里的文字（用户回车才触发）
              checkbox → "1" 打勾 / "0" 未打勾
              button   → 面板里 input/checkbox 拼成的 JSON 文本，键=项id、值=字符串，
                         如 {"demo":"xxx","auto_send":"1"}（image 项不在里面）
                         按钮写了 group → 只含 group 相同的项；没写 group → 收整个面板
              image    → 平时不调；用户点「获取图片」时 value 固定是 ""
      返回值：返回 "" 或 None = 成功（button / image 成功后会重建面板 → 重新调 get_config_list，
              所以想让图片刷新，就让 get_config_list 返回新的 default）；
              返回非空文字 = 提示/失败原因，界面弹出来。

    例（把 id 和存值方式换成自己的）：
    cfg = {"demo": "xxx", "auto_send": "1"}     # 实际一般从 json 文件读

    def set_config_value(id, value):
        if id == "demo":                  # 输入框
            cfg["demo"] = value
            save_cfg()
            return "已保存"                # 返回 "" 则成功不弹窗
        if id == "auto_send":             # 复选框：value 就是 "1" / "0"
            cfg["auto_send"] = value
            save_cfg()
            return "自动发送：" + ("开" if value == "1" else "关")
        if id == "qr":                    # 图片项点了「获取图片」，value == ""
            cfg["qr"] = make_qr()         # 重新生成图；get_config_list 里 default 用这个路径
            return ""
        if id == "save_a":                # 带 group="A" 的按钮：只收到 A 组的项
            data = json.loads(value)      # {"demo": "xxx"}
            cfg.update(data)
            save_cfg()
            return "已保存：" + data.get("demo", "")
        if id == "reload":                # 没写 group 的按钮：收到整个面板
            data = json.loads(value)      # {"demo": "...", "auto_send": "1"}
            cfg.update(data)
            return "已重载"
        return ""
    """


def get_plugin_info(uuid):
    import qiancao_sdk
    global api
    api = qiancao_sdk.QQApi(uuid)
    return {
        "name": "我的机器人",
        "version": "1.0.0",
        "version2": 1, #用于判断是否需要更新的 整数版本号
        "sdk": 2, # SDK 版本 固定 2 必须存在
        "icon":"⚫", #可链接 本地图片路径 特殊表情 文本
        "author": "me",
        "id":"test_1", #由于上传插件市场的id 建议使用作者+时间戳
        "description": "支持多种匹配",
        "event":[{"key":"GROUP_MEMBER_ADD","fun":""}],
        #与 @equals 等注册方式 二选一 也可以并存 但是Ai 写代码 我建议你使用 get_plugin_info 因为 工具提供了一个 替换方法 方便ai在不重写整个文件替换方法 但是 没法替换指令 当然你使用 get_plugin_info 添加指令 就可以替换这个函数 进行小范围写个 同时可以让用户 方便查看写了什么指令
        "equals": [ #相等
            {"key": "/ping", "fun": "on_ping","role": 0} #role 为触发人等级 -1禁用 0全部 1后台管理 2机器人管理 3群主 4群管理员 5群内代管 【输入4 代表 权限小于等于4都可以执行 】
        ],
        "contains": [
            #{"key": "天气", "fun": "on_weather", "case_sensitive": False}
        ],
        "startswith": [
            #{"key": "天气", "fun": "query_weather"} #匹配指令头 有对应的 query_weather 函数即可
        ],
        "regex": [
            {"key": r"^/echo (.+)$", "fun": "on_echo"} #正则
        ],
        "endswith":[
            #{"key": "天气", "fun": "query_weather"}
        ]
    }
#插件被启用 载入时如果是启用也会调
def on_enable(): #不用可以删除
    pass
#禁用
def on_disable(): #不用可以删除
    pass
#插件被卸载
def on_unload(): #不用可以删除
    pass

#用户点击设置 如果不创建窗口可以删除 使用TK创建 不要启动线程来管理窗口 必须得堵塞主线程
def on_set(): #不用可以删除
    pass

def on_ping(msg):
    return "pong"

def on_echo(msg):
    return "你的id: " + msg.user

)QDOC4");
    return s;
}

static QString docSdk()
{
    QString s = QStringLiteral(R"QDOC5(================提供的api=============
# 以下为 qiancao_sdk.py 的接口签名与说明（实现省略为 ...）。方法名/参数以此为准，别自己编。
# 用法原则：**优先用普通同步函数 + 返回值**（如 r = api.get_groups_info(appid, gid)，直接拿 dict）。
#   - 需要「先发提醒/内容，再继续执行后面的逻辑」时，用 async def handler + await api.xxx_async(...) /
#     await api.send_messageEx_async(msg, 文本)（等这一步完成再往下跑）。
#   - 只是怕等待堵塞、想避免占线程时，也可以改用对应的 xxx_async（返回值同样是解析好的 dict）。
#   - send_msgEx / send_messageEx 默认 wait=False：发出去立刻返回 {}、不堵塞，不关心返回值时直接用；别传 wait=True。
#   - 多个互不依赖的查询可用 await asyncio.gather(...) 并发；同步耗时调用可 await asyncio.to_thread(...)。
#   同步：        info = api.get_groups_info(msg.appid, msg.groupid)
#   先提醒再继续：async def h(msg): await api.send_messageEx_async(msg, "正在查询…"); info = api.get_groups_info(msg.appid, msg.groupid)
================== qiancao_sdk.py（精简） ==================
class QQApi:
    API_OUTLOG = 1
    API_SEND_MESSAGES = 2
    ...

    def outlog(self, text: str, color_rgb: Optional[int] = None) -> Dict:
        ...

    def send_messageEx(self,msg: qq_api.MessageEvent, text: str, is_wakeup: bool = False, wait: bool = False,
                       recall_sec: int = 0) -> Dict:
        """发送消息（传入 MessageEvent）。
        默认**异步**：调用立刻返回 {}，不堵塞当前线程，框架自己在后台发。
        wait=True 才同步堵塞、返回真实响应。

        :recall_sec: 发送后多少秒**自动撤回**（0 = 不撤）。框架上限 110 秒，给更大的值按 110 算。
                           走的是框架的环形缓冲（1 秒 1 槽），到点自动 delete_messages，不看结果。
        """
        ...

    def send_message(self,appid: int, type_: int, openid: str, text: str,msgid: str = "", is_wakeup: bool = False, wait: bool = False,
                     recall_sec: int = 0) -> Dict:
        """
        发送普通消息。
        :type_: 消息类型，0=群聊，1=频道，2=私聊，3=频道私聊
        :openid: 接收者的 openid
        :text: 消息内容
        :message_reference: 引用消息ID（可选）
        :msgid: 消息ID，空字符串表示主动模式
        :is_wakeup: 是否为私聊的唤醒消息（与 msgid 互斥，仅私聊有效）
        :wait: 默认 False = **异步**：调用立刻返回 {}，框架在后台发送，插件线程不堵塞；
                     True = 同步堵塞，等发送完成并返回真实响应（需要判断发送成败时才用）。
        :recall_sec: 发送后多少秒**自动撤回**（0 = 不撤，上限 110）。带媒体标签时
                           图片/语音/视频的多段也是各撤各的，不只是正文。
        """
        ...

    def send_msgEx(self, msg: qq_api.MessageEvent, text: str,
                   is_wakeup: bool = False, wait: bool = False, recall_sec: int = 0) -> Dict:
        """发送消息（传入 MessageEvent）。等同 send_messageEx。"""
        ...

    def send_msg(self, appid: int, type_: int, openid: str, text: str,
                 msgid: str = "", is_wakeup: bool = False, wait: bool = False,
                 recall_sec: int = 0) -> Dict:
        """发送普通消息。等同 send_message。"""
        ...

    async def send_message_async(self, appid: int, type_: int, openid: str, text: str,
                                 msgid: str = "", is_wakeup: bool = False,
                                 recall_sec: int = 0) -> Dict:
        """
            @equals("查询")
            async def 查询(msg):
                r = await api.send_message_async(msg.appid, msg.type, msg.groupid, "正在查询…", msg.msgid)
                if r.get("id"):          # ← 这里已经拿到「真实响应」了，可以继续做后续逻辑
                    ...

        :return: 已解析的 dict（框架回的是 JSON 文本，这里自动 json.loads；
                 解析失败时返回 ``{"raw": 原始字符串}``）。
                 超时仍没等到回执时返回 ``{"error": "timeout", "req_id": ...}``。
        """
        ...

    async def send_messageEx_async(self, msg: qq_api.MessageEvent, text: str, is_wakeup: bool = False,
                                   recall_sec: int = 0) -> Dict:
        """**真异步**发送（传入 MessageEvent），等框架回调回来再继续。用法同 send_message_async。

        :return: 已解析的 dict（同上）。
        """
        ...

    def send_ark(self, appid: int,type_: int, openid: str, ark: Union[Dict, str],
                 msgid: str = "", is_wakeup: bool = False, recall_sec: int = 0) -> Dict:
        """
        发送 ARK 卡片消息。
        :type_: 消息类型，0=群聊，1=频道，2=私聊，3=频道私聊
        :openid: 接收者 openid
        :ark: ARK 数据（字典或 JSON 字符串） {"content":{"description":"深圳 多云转晴 24°C~32°C，紫外线强，注意防晒","pic_url":"https://xx.png","title":"今日天气预报","url":"https://xxx"},"type":"tuwen"}
        :msgid: 消息ID，空字符串表示主动模式
        :is_wakeup: 是否为私聊的唤醒消息（与 msgid 互斥，仅私聊有效）
        :recall_sec: 发送后多少秒**自动撤回**（0 = 不撤，上限 110）。
        """
        ...

    def delete_message(self,appid: int, type_: int, openid: str, msgid: str) -> Dict:
        """
        删除消息。
        :type_: 消息类型，0=群聊，1=频道，2=私聊，3=频道私聊
        :openid: 会话对象ID
        :msgid: 要删除的消息ID
        """
        ...

    def generate_share_link(self,appid:int, callback_data: str) -> Dict:
        """
        生成分享链接。
        :callback_data: 回调数据
        """
        ...

    def respond_interaction(self, appid: int,interaction_id: str, code: int, data: str) -> Dict:
        """
        响应交互事件。
        :interaction_id: 交互ID
        :code: 响应码（如 0 表示成功）
        :data: 响应数据（JSON 字符串）
        """
        ...

    def botlist(self) -> List[Dict[str, Any]]:
        """
        获取 Bot 列表，每个字典包含以下字段（由 C++ 提供）：
)QDOC5");
    s += QStringLiteral(R"QDOC6(        - appid, name, qq, avatarPath, received, send, online, id, union_openid, startup_time
        - online_duration: 已格式化的在线时长字符串，例如 "2天3小时5分钟"
        """
        ...

    def get_openid(self,appid: int ,user_id:int) -> Dict:
        ...

    def get_user_name(self,appid:int ,user_id: Union[int, str], use_default: bool = True) -> Dict:
        """取昵称。

        :user_id: 文本：短 id（1024 或 "1024"）与 32 字节长 id 都认，内部统一转字符串
        :use_default: True 取默认昵称（用户自己设的/原始的）；
                            False 只取**审核后的安全昵称**，没有审核结果时昵称为空，
                            调用方自己回退（例如显示短 id）
        """
        ...

    def http_request(self, url: str, method: str = "GET", headers: dict = None, body: bytes = None, timeout: int = 30) -> dict:
        ...

    def get_user_id(self, appid: int, user: str) -> Dict:
        """
        按 32 字节 openid 换框架短 id（整数）
        :appid: Bot appid
        :user: 32字节那个（文本）
        :return: 框架回包，短 id 形如 "1024" 或 {"user_id": 1024}
        """
        ...

    def add_timer(self, appid: int, remark: str, time_str: str, execute_count: int, code: str) -> Dict:
        """
        添加定时任务
        :appid: Bot appid
        :remark: 备注（参数1）
        :time_str: 定时时间（参数2）
        :execute_count: 执行次数，超出销毁（参数3）
        :code: Python代码（参数4）
        """
        ...

    def ai_chat(self,model: str, content: str, timeout: int = 30) -> Dict:
        """
        AI对话 本api禁止 外部插件使用 只允许框架内部 py代码使用
        :appid: Bot appid
        :model: 模型名称（参数1）
        :content: 提交内容（参数2）
        :timeout: 超时时间（ms），对应C++的_3
        """
        ...

    def get_member(self,appid: int,  openid : str, uset : str) -> Dict:
        """
        查询 某个用户 在群 昵称 身份
        :appid: Bot appid
        :openid: 群id（参数1）
        :uset: 用户id（参数2）
        """
        ...

    def get_member_list(self,appid: int,  openid : str, cursor : str) -> Dict:
        """
        获取指定群成员列表 返回json 这个是未开放的api 保留
        :appid: Bot appid
        :openid: 群id（参数1）
        :cursor: 每次30个 传这个继续获取下一个
        """
        ...

    def get_groups_info(self, appid: int, group_openid: str) -> Dict:
        """
        获取指定群的基本信息。
        :appid: Bot appid
        :group_openid: 群 openid
        :return: 群信息（JSON 字符串或字典，由 C++ 返回）
        """
        ...

    def get_groups_bot_state(self, appid: int, group_openid: str) -> Dict:
        """
        获取机器人在指定群内的状态（如是否被禁言等）。
        :appid: Bot appid
        :group_openid: 群 openid
        :return: 状态信息（JSON 字符串）
        """
        ...

    def set_join_request(self, appid: int, group_openid: str, user_openid: str,
                         approve: bool, request_id: str = "",
                         reject_reason: str = "", blacklist: bool = False) -> Dict:
        """
        处理加群请求（同意/拒绝）。
        :appid: Bot appid
        :group_openid: 群 openid
        :user_openid: 申请用户的 openid
        :approve: True=同意，False=拒绝
        :request_id: 请求 ID（可选，从请求列表中获取）
        :reject_reason: 拒绝理由（可选）
        :blacklist: 是否拉黑该用户（可选，默认 False）
        :return: 操作结果（JSON 字符串）
        """
        ...

    def get_join_request_list(self, appid: int, group_openid: str) -> Dict:
        """
        获取指定群的加群请求列表。
        :appid: Bot appid
        :group_openid: 群 openid
        :return: {"list":[{"join_request_id":"xxx","risk_tips":"","union_openid":"...","member_openid":"...","username":"๑҉环绕᭄ꦿ໌້ᮨ","apply_at":"2026-08-10T23:06:21+08:00","apply_source":"self_apply","invited_by":"","bot":false,"verify_info":{"method":"admin_review_qa","verify_message":"","review_qa_list":[{"question":"1","answer":"1"}]}}],"next_cursor":"1785949822131345"}
        """
        ...

    def set_mute_g(self, appid: int, group_openid: str, members: Union[List[Dict], str]) -> Dict:
        """
        设置群内成员禁言（批量）。
        :appid: Bot appid
        :group_openid: 群 openid
        :members: 禁言设置列表（JSON 数组字符串 或 列表对象），
                        每个元素包含 user_openid 和 duration_seconds 等字段。
        :return: 操作结果（JSON 字符串）
        """
        ...

    def get_mute_list_g(self, appid: int, group_openid: str) -> Dict:
        """
        获取指定群的禁言成员列表。
        :appid: Bot appid
        :group_openid: 群 openid
        :return:  {"global_rule":{"mode":"none","schedule_rules":[],"recurring_rules":[]},"members":[{"member_openid":"...","mute_expire_at":"2026-08-11T11:02:12+08:00","username":"云猫猫💐","union_openid":"..."}]}
        """
        ...

    def get_group_announces(self, appid: int, group_openid: str,
                            cursor: str = "", limit: int = 10) -> Dict:
        """
        查询群公告列表（分页）。
        :appid: Bot appid
        :group_openid: 群 openid
        :cursor: 分页游标，首页传空串
        :limit: 单页数量，默认 10、最大 50（超出按 50；<=0 走框架默认 10）
        :return: {"announces":[{"content":"公告测试","publish_time":"2026-12-03T16:31:08+08:00",
                                "pinned":true,"publisher_openid":"B5D2...","publisher_name":"xxx",
                                "read_count":2,"images":["https://..."],"type":"announcement"}],
                  "next_cursor":""}
                 type：announcement=公告 / instruction=入群须知（只在首页、排最前、read_count 恒 0）
                 next_cursor 为空 = 没有更多
        ⚠ 平台错误码 11253 = 应用无接口访问权限（仅白名单机器人可用）
        """
        ...

    def remov_members(self, appid: int, group_openid: str,user_list : str,add_to_member_blacklist : bool) -> Dict:
        """
        批量移除成员
        :appid: Bot appid
        :group_openid: 群 openid
        :user_list ,被踢出id  英文逗号分割 如a,b,c
        :add_to_member_blacklist 添加到黑名单
        """
        ...

    def get_group_blacklist(self, appid: int, group_openid: str,cursor : str) -> Dict:
        """
        查询群黑名单
        :appid: Bot appid
        :group_openid: 群 openid
        :cursor ,查询下标 第一次可空
        """
        ...

    def get_group_blacklist(self, appid: int, group_openid: str,user_list : str,op:bool) -> Dict:
        """
        设置群黑名单
        :appid: Bot appid
        :group_openid: 群 openid
        :user_list ,用户id列表 英文逗号分割
        :op ,True 为添加
        """
        ...

    def reload_plugin(self, package_json: str = "") -> Dict:
        """5 秒后重载 / 更新**自己**（框架等这次调用返回之后才动手，所以是安全的）。

        :package_json: 空串 = 只重载自己；
            插件市场那条 JSON（含 ``downloadUrl`` / ``downloadUrl_linux`` / ``index`` /
            ``type`` / ``id`` / ``name``）= 先下载覆盖更新，再重载。
            也可以把市场接口的原始返回（``[{...}]`` 或 ``{"plugins": [{...}]}``）整段传进来，
            框架按 id / name 挑出自己那一条。
        :return: ``{"ok": true, "msg": ..., "delay": 5}``；参数不合法时 ``{"ok": false, "msg": ...}``
        """
        ...

    async def send_ark_async(self, appid: int, type_: int, openid: str, ark: Union[Dict, str],
                             msgid: str = "", is_wakeup: bool = False) -> Dict:
        """异步发 ARK 卡片，等发送完成再继续。"""
        ...

    async def delete_message_async(self, appid: int, type_: int, openid: str, msgid: str) -> Dict:
        """异步撤回消息。"""
        ...

    async def generate_share_link_async(self, appid: int, callback_data: str) -> Dict:
        """异步生成分享链接。"""
        ...

    async def respond_interaction_async(self, appid: int, interaction_id: str, code: int, data: str) -> Dict:
        """异步响应交互事件。"""
        ...

    async def get_member_async(self, appid: int, openid: str, uset: str) -> Dict:
        """异步查询某用户在该群的昵称/身份。"""
        ...

    async def get_member_list_async(self, appid: int, openid: str, cursor: str) -> Dict:
        """异步获取群成员列表（每次 30 个，cursor 续取）。"""
        ...

    async def get_groups_info_async(self, appid: int, group_openid: str) -> Dict:
        """异步获取群基本信息。"""
        ...

    async def get_groups_bot_state_async(self, appid: int, group_openid: str) -> Dict:
        """异步获取机器人在群内的状态。"""
        ...

    async def set_join_request_async(self, appid: int, group_openid: str, user_openid: str,
                                     approve: bool, request_id: str = "",
                                     reject_reason: str = "", blacklist: bool = False) -> Dict:
        """异步处理加群请求（同意/拒绝）。"""
        ...

    async def get_join_request_list_async(self, appid: int, group_openid: str) -> Dict:
        """异步获取加群请求列表。"""
        ...

    async def set_mute_g_async(self, appid: int, group_openid: str, members: Union[List[Dict], str]) -> Dict:
        """异步设置群成员禁言（批量）。"""
        ...

    async def get_mute_list_g_async(self, appid: int, group_openid: str) -> Dict:
        """异步获取群禁言列表。"""
        ...

    async def get_group_announces_async(self, appid: int, group_openid: str,
                                        cursor: str = "", limit: int = 10) -> Dict:
        """异步查询群公告列表（分页）。cursor 首页传空串；limit 默认 10、最大 50。"""
        ...

    async def remov_members_async(self, appid: int, group_openid: str, user_list: str,
                                  add_to_member_blacklist: bool) -> Dict:
        """异步批量移除成员。"""
        ...

    async def get_group_blacklist_async(self, appid: int, group_openid: str, cursor: str) -> Dict:
        """异步查询群黑名单。"""
        ...

)QDOC6");
    s += QStringLiteral(R"QDOC7(    async def set_group_blacklist_async(self, appid: int, group_openid: str, user_list: str, op: bool) -> Dict:
        """异步设置群黑名单（op=True 为添加）。"""
        ...

)QDOC7");
    return s;
}

static QString docButton()
{
    QString s = QStringLiteral(R"QDOC8(class ButtonGroup:
    def add(self,
            name: str,                         # 按钮显示文本
            data: str,                         # 按钮携带的数据（回调时返回）
            action_type: int = 2,              # 动作类型：0=链接,1=回调,2=发送（默认2）
            btn_id: str = None,                # 按钮唯一ID，不传则自动生成
            enter: bool = False,               # 是否立即发送（点击后立即执行）
            reply: bool = False,               # 是否引用原消息
            color: int = 1,                    # 按钮颜色样式，默认1
            permission_type: int = 2,          # 权限类型：0=部分人,1=管理员,2=全部（默认2）
            specify_users: list = None,        # 指定可用用户列表（permission_type=0时有效）
            visited_label: str = "visited",    # 回调后按钮显示的文本（默认"visited"）
            unsupport_tip: str = None,         # 不支持时的提示文本（回调code4弹窗）
            modal_content: str = None,         # 确认框内容（最多40字符）
            modal_confirm: str = None,         # 确认按钮文本（最多4字符）
            modal_cancel: str = None,          # 取消按钮文本（最多4字符）
            subscribe_id: int = None,          # 订阅模板ID（整数）
            custom_subscribe_id: str = None):  # 自定义订阅模板ID（字符串）
        """
        在当前行追加一个按钮，完成后不移动列（直接追加）。
        若想换行，请调用 newrow() 方法。
        """
        ...

    def newrow(self):
        """换行：新增一行，后续 add 将添加到新行"""
        ...

    def to_json(self, indent=None) -> str:
        """输出符合标准格式的 JSON 字符串，顶层包含 content.rows"""
        ...
)QDOC8");
    return s;
}

static QString getDocText(const QString &rawKey)
{
    const QString k = rawKey.trimmed().toLower();
    if (k.isEmpty() || k == QLatin1String("list") || k == QLatin1String("help")
        || k == QLatin1String("index") || k == QStringLiteral("目录") || k == QStringLiteral("帮助"))
        return QStringLiteral("可用文档（get_doc p1=名字；rules 已默认在系统提示里，不用再取）：\n"
                              "main   = 消息结构体 msg 字段 + main.py 模板（指令注册、配置面板、get_plugin_info、生命周期）\n"
                              "events = 可订阅事件类型（频道/群聊/互动）\n"
                              "sdk    = qiancao_sdk / QQApi 接口说明（发消息、群管理、定时器等）\n"
                              "button = ButtonGroup 按钮完整参数");
    if (k == QLatin1String("rules") || k == QLatin1String("rule") || k == QStringLiteral("规范")
        || k == QStringLiteral("开发规范") || k == QStringLiteral("注意") || k == QStringLiteral("要求"))
        return docRules();
    if (k == QLatin1String("msg") || k == QLatin1String("message") || k == QLatin1String("msgstruct")
        || k == QLatin1String("main") || k == QLatin1String("main.py") || k == QLatin1String("template")
        || k == QStringLiteral("消息") || k == QStringLiteral("消息结构体") || k == QStringLiteral("结构体")
        || k == QStringLiteral("模板") || k == QStringLiteral("示例"))
        return docMsg() + docMain();   // 消息结构体 + main.py 模板 放同一页
    if (k == QLatin1String("events") || k == QLatin1String("event") || k == QStringLiteral("事件")
        || k == QStringLiteral("事件类型"))
        return docEvents();
    if (k == QLatin1String("sdk") || k == QLatin1String("api") || k == QLatin1String("qqapi")
        || k == QLatin1String("qiancao_sdk") || k == QStringLiteral("接口"))
        return docSdk();
    if (k == QLatin1String("button") || k == QLatin1String("buttons") || k == QLatin1String("buttongroup")
        || k == QStringLiteral("按钮") || k == QStringLiteral("按钮组"))
        return docButton();
    if (k == QLatin1String("all") || k == QStringLiteral("全部") || k == QStringLiteral("所有"))
        return docRules() + docMsg() + docMain() + docEvents() + docSdk() + docButton();
    return QStringLiteral("未知文档「%1」。可用：main（消息结构体+模板）/ events / sdk / button（p1 空=看目录）").arg(rawKey.trimmed());
}

// 常用 API 速记：默认进系统提示（写插件几乎每次都要用，不值得再调工具取）
static QString docCommonApi()
{
    return QStringLiteral(
        "\n======= 常用 API =======\n"
        "# 发送消息：api.send_msgEx(msg, 文本, is_wakeup=False, wait=False, recall_sec=0)\n"
        "#   默认异步、不等结果、不阻塞；msg 传事件对象即可（自动按来源发到群/私聊/频道），不用管 msgid\n"
        "#   引用回复：api.send_msgEx(msg, msg.replyto + \"回复内容\")\n"
        "#   自动撤回：api.send_msgEx(msg, \"文本\", recall_sec=30)   # 0=不撤，上限 110 秒\n"
        "#   要等发送完成再继续：handler 写 async def，r = await api.send_messageEx_async(msg, 文本)（⚠ async handler 的 return 不会发出去，要回内容得自己 await 发）\n"
        "# 按钮：bg = ButtonGroup()\n"
        "#       bg.add(\"按钮文字\", \"点击携带的数据\")  # action_type: 0=链接 1=回调 2=发送(默认，点一下把 data 发到聊天框)\n"
        "#       bg.add(\"第二行\", \"数据\"); bg.newrow()  # newrow()=换行，之后的 add 进新行\n"
        "#       api.send_msgEx(msg, \"正文\" + bg.to_json())  # to_json() 自带标记，直接拼在正文后\n"
        "#   可选：enter=True 点击立即发送、modal_content=\"确认文案\" 弹确认框、color 样式、permission_type 权限等（完整见 get_doc(p1=button)）\n"
        "# 其他常用：api.get_groups_info(appid, gid) / api.get_user_name(appid, uid) / api.http_request(url) / api.add_timer(...)\n");
}

static QString buildGSystem()
{
    // 默认进系统提示 = 整理后的开发规范（rules）+ 常用 API 速记；
    // 其余大块文档（msg+main 模板 / 事件表 / SDK 全量接口 / 按钮完整参数）调 get_doc 按需取。
    return docRules() + docCommonApi() + QStringLiteral(
        "\n需要详细文档时调 get_doc，p1 传对应名字（一次只取用得上的，别一口气全取）：\n"
        "get_doc(p1=main)   → 消息结构体 msg 字段 + main.py 模板（指令注册、配置面板、get_plugin_info、生命周期）\n"
        "get_doc(p1=events) → 可订阅事件类型（频道/群聊/互动）\n"
        "get_doc(p1=sdk)    → qiancao_sdk / QQApi 接口说明书（发消息、群管理、定时器等）\n"
        "get_doc(p1=button) → ButtonGroup 按钮完整参数\n");
}
QString g_system = buildGSystem();

CodeEditor::CodeEditor(QWidget *parent) : QPlainTextEdit(parent)
{
    lineNumberArea = new LineNumberArea(this);

    connect(this, &CodeEditor::blockCountChanged, this, &CodeEditor::updateLineNumberAreaWidth);
    connect(this, &CodeEditor::updateRequest, this, &CodeEditor::updateLineNumberArea);
    connect(this, &CodeEditor::cursorPositionChanged, this, &CodeEditor::highlightCurrentLine);

    updateLineNumberAreaWidth(0);
    highlightCurrentLine();
}

int CodeEditor::lineNumberAreaWidth()
{
    int digits = 1;
    int maxLines = blockCount();
    while (maxLines >= 10) {
        maxLines /= 10;
        ++digits;
    }
    int space = 12 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits;
    return space;
}

void CodeEditor::updateLineNumberAreaWidth(int /* newBlockCount */)
{
    setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
}

void CodeEditor::updateLineNumberArea(const QRect &rect, int dy)
{
    if (dy)
        lineNumberArea->scroll(0, dy);
    else
        lineNumberArea->update(0, rect.y(), lineNumberArea->width(), rect.height());

    if (rect.contains(viewport()->rect()))
        updateLineNumberAreaWidth(0);
}

void CodeEditor::resizeEvent(QResizeEvent *e)
{
    QPlainTextEdit::resizeEvent(e);
    QRect cr = contentsRect();
    lineNumberArea->setGeometry(QRect(cr.left(), cr.top(), lineNumberAreaWidth(), cr.height()));
}

void CodeEditor::highlightCurrentLine()
{
    QList<QTextEdit::ExtraSelection> extraSelections;
    if (!isReadOnly()) {
        QTextEdit::ExtraSelection selection;
        selection.format.setBackground(QColor(0xFFF0DE));
        selection.format.setProperty(QTextFormat::FullWidthSelection, true);
        selection.cursor = textCursor();
        selection.cursor.clearSelection();
        extraSelections.append(selection);
    }
    setExtraSelections(extraSelections);
}

void CodeEditor::lineNumberAreaPaintEvent(QPaintEvent *event)
{
    QPainter painter(lineNumberArea);
    painter.fillRect(event->rect(), QColor(0xF7EFE5));

    QTextBlock block = firstVisibleBlock();
    int blockNumber = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());

    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            QString number = QString::number(blockNumber + 1);
            painter.setPen(QColor(0x8A8A8A));
            painter.drawText(0, top, lineNumberArea->width() - 4, fontMetrics().height(),
                             Qt::AlignRight, number);
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++blockNumber;
    }
}


// ─────────────────────────────────────────────────────────────
//  动作流：右栏只显示「AI 干了什么」
//    · 用户消息 → 右侧浅绿气泡
//    · AI 正文  → 全宽浅色块，走极简 markdown（不再套深色代码框）
//    · AI 思考  → 灰色小字
//    · 工具调用 → 圆角小标签，一行放不下自动换行（上百个也只占几行）
// ─────────────────────────────────────────────────────────────
// 真正把滚动条推到底。m_programScroll 挡住 onScrollChanged，免得程序滚动被当成
// 「用户自己往上翻」而把 zdgd 关掉。
void AppWindow::snapToBottom()
{
    if (!m_scroll) return;
    QScrollBar *bar = m_scroll->verticalScrollBar();
    const bool was = m_programScroll;
    m_programScroll = true;
    bar->setValue(bar->maximum());
    m_programScroll = was;
}

// 贴底。⚠ 立刻 setValue(maximum()) 常常滚不到底：
//   ① 刚 insertWidget 的块还没参与布局，maximum() 还是旧值（加载会话最明显 —
//      几十条消息一次性铺进去，还可能有一堆 deleteLater 的旧块等着回收）；
//   ② 自动换行的长文本 / 图片标签，高度要到下一趟布局才定下来。
// 所以立刻滚一次（流式追加时够用），再排一个 0ms 的 timer 在事件循环里滚一次，
// 那次里面再补一个 60ms 的（等高度稳定）。timer 可重启 → 加载会话时几十次调用
// 只排最后一次，不会堆一串回调把界面拖着来回跳。
void AppWindow::scrollToBottom()
{
    if (!m_scroll) return;

    snapToBottom();

    if (!m_scrollTimer) {
        m_scrollTimer = new QTimer(this);
        m_scrollTimer->setSingleShot(true);
        connect(m_scrollTimer, &QTimer::timeout, this, [this]() {
            if (!m_scroll || !zdgd) return;          // 这期间用户自己往上翻了就别拽回来
            snapToBottom();
            QTimer::singleShot(60, this, [this]() {
                if (!m_scroll || !zdgd) return;
                snapToBottom();
            });
        });
    }
    m_scrollTimer->start(0);
}

void AppWindow::clearStream()
{
    if (!m_streamLayout) return;
    while (m_streamLayout->count() > 1) {          // 末尾那个 stretch 要留着
        QLayoutItem *it = m_streamLayout->takeAt(0);
        if (it->widget()) {
            // 先从布局摘下来还不够：widget 仍是 m_streamHost 的可见子控件，
            // 停在旧几何位置上，会把宿主撑得比实际高 → 贴底时滚到「假底部」。
            it->widget()->hide();
            it->widget()->deleteLater();
        }
        delete it;
    }
    m_chipRow = nullptr;
    m_chipFlow = nullptr;
    m_liveLabel = nullptr;
    m_liveKind.clear();
    m_shownImgPaths.clear();                       // 新一轮/清空：图可以重新贴
    if (m_liveTimer && m_liveTimer->isActive()) m_liveTimer->stop();
    m_liveText.clear();
    m_livePending.clear();
}

// 起一个「标题 + 正文」块，正文标签挂在 m_liveLabel 上，流式时往里灌字
QWidget *AppWindow::newEventBox(const QString &headText)
{
    QWidget *box = new QWidget(m_streamHost);
    box->setAttribute(Qt::WA_StyledBackground, true);

    QVBoxLayout *v = new QVBoxLayout(box);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(3);

    if (!headText.isEmpty()) {
        QLabel *head = new QLabel(headText, box);
        head->setStyleSheet(QStringLiteral("color:#9A9384; font-size:12px; font-weight:600;"));
        v->addWidget(head);
    }

    QLabel *body = new QLabel(box);
    body->setWordWrap(true);
    body->setTextFormat(Qt::PlainText);             // 流式阶段先纯文本，收尾再转富文本
    body->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    body->setStyleSheet(QStringLiteral("color:#333B44; font-size:13px;"));
    attachRichLabel(body);                          // 收尾转富文本后，点图/双击放大直接用
    v->addWidget(body);

    m_streamLayout->insertWidget(m_streamLayout->count() - 1, box);
    m_liveLabel = body;
    m_liveText.clear();                            // 新块从零开始累积
    m_livePending.clear();
    m_chipRow = nullptr;                            // 正文块之后，工具标签另起一行
    m_chipFlow = nullptr;
    if (zdgd) scrollToBottom();
    return box;
}

void AppWindow::addTextEvent(MessageType type, const QString &text)
{
    const QString t = text.trimmed();
    if (t.isEmpty() || !m_streamLayout) return;

    if (type == MessageType::User) {
        QWidget *row = new QWidget(m_streamHost);
        QHBoxLayout *h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        h->addStretch(1);

        QLabel *bubble = new QLabel(row);
        bubble->setWordWrap(true);
        bubble->setTextFormat(Qt::PlainText);
        bubble->setText(t);
        bubble->setMaximumWidth(560);
        bubble->setTextInteractionFlags(Qt::TextSelectableByMouse);
        bubble->setStyleSheet(QStringLiteral(
            "background:#E9F7EC; color:#22402A; border:1px solid #CFE8D6;"
            "border-radius:10px; padding:8px 12px; font-size:13px;"));
        h->addWidget(bubble);

        m_streamLayout->insertWidget(m_streamLayout->count() - 1, row);
        m_chipRow = nullptr; m_chipFlow = nullptr; m_liveLabel = nullptr;
        if (zdgd) scrollToBottom();
        return;
    }

    QLabel *l = new QLabel(m_streamHost);
    l->setWordWrap(true);
    l->setTextFormat(Qt::RichText);
    l->setText(mdToHtml(t));
    l->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    attachRichLabel(l);                      // 点图/双击放大 + 右键菜单

    if (type == MessageType::sk) {
        l->setStyleSheet(QStringLiteral("color:#9A9384; font-size:12px; padding:0 2px;"));
    } else {
        l->setStyleSheet(QStringLiteral("color:#333B44; font-size:13px; padding:0 2px;"));
    }
    m_streamLayout->insertWidget(m_streamLayout->count() - 1, l);
    m_chipRow = nullptr; m_chipFlow = nullptr; m_liveLabel = nullptr;
    if (zdgd) scrollToBottom();
}

void AppWindow::beginChipRow()
{
    m_chipRow = new QWidget(m_streamHost);
    m_chipRow->setObjectName(QStringLiteral("chipRow"));
    m_chipFlow = new FlowLayout(m_chipRow, 0, 8, 8);
    m_streamLayout->insertWidget(m_streamLayout->count() - 1, m_chipRow);
}

// 工具名 + 参数 → 一句人话标签，路径只留文件名
QString AppWindow::chipTextFor(const QString &name, const QString &args)
{
    QJsonObject o;
    const QJsonDocument d = QJsonDocument::fromJson(args.toUtf8());
    if (d.isObject()) o = d.object();

    const QString p1 = o.value(QStringLiteral("p1")).toString();
    const QString p2 = o.value(QStringLiteral("p2")).toString();

    const auto file = [](const QString &s) {
        const QString n = QFileInfo(s).fileName();
        return n.isEmpty() ? s : n;
    };
    const auto clip = [](const QString &s, int n) {
        const QString t = s.simplified();
        return t.size() > n ? t.left(n) + QStringLiteral("…") : t;
    };

    if (name == QLatin1String("get_doc")) {
        return QStringLiteral("📖 文档 ") + (p1.isEmpty() ? QStringLiteral("目录") : clip(p1, 16));
    }
    if (name == QLatin1String("write_note")) {
        if (p2.compare(QStringLiteral("clear"), Qt::CaseInsensitive) == 0) return QStringLiteral("📝 清空笔记");
        if (p2.compare(QStringLiteral("replace"), Qt::CaseInsensitive) == 0) return QStringLiteral("📝 重写笔记");
        return QStringLiteral("📝 记笔记 +%1 字").arg(p1.trimmed().size());
    }
    if (name == QLatin1String("draw_image"))       return QStringLiteral("🎨 画 ") + clip(p1, 20);
    if (name == QLatin1String("w_file"))           return QStringLiteral("📄 写 ") + file(p1);
    if (name == QLatin1String("edit_file"))        return QStringLiteral("✏ 改 ") + file(p1);
    if (name == QLatin1String("edit_lines"))       return QStringLiteral("✏ 改 ") + file(p1);
    if (name == QLatin1String("append_file"))      return QStringLiteral("➕ 追加 ") + file(p1);
    if (name == QLatin1String("read_file")) {
        // 模型不一定规规矩矩用 p4，format/encoding 也认（原始参数，没走 normalize）
        const QString f4 = o.value(QStringLiteral("p4")).toString()
                         + o.value(QStringLiteral("format")).toString()
                         + o.value(QStringLiteral("encoding")).toString();
        const QString low = f4.toLower();
        if (low.contains(QLatin1String("hex")))   return QStringLiteral("🔍 读 hex ") + file(p1);
        if (low.contains(QLatin1String("b64")) || low.contains(QLatin1String("base64")))
                                                  return QStringLiteral("🔍 读 base64 ") + file(p1);
        return QStringLiteral("🔍 读 ") + file(p1);
    }
    if (name == QLatin1String("list_files")) {
        const QString md = o.value(QStringLiteral("p3")).toString().trimmed();
        const QString ex = o.value(QStringLiteral("p2")).toString().trimmed();
        QString tag;
        if (md.contains(QStringLiteral("dir"), Qt::CaseInsensitive) || md.contains(QStringLiteral("目录"))
            || md.contains(QStringLiteral("文件夹")))
            tag = QStringLiteral(" · 仅文件夹");
        else if (!ex.isEmpty())
            tag = QStringLiteral(" · ") + clip(ex, 14);
        return QStringLiteral("📁 看目录") + (p1.isEmpty() ? QString() : QLatin1Char(' ') + clip(p1, 14)) + tag;
    }
    if (name == QLatin1String("grep_files"))       return QStringLiteral("🔎 搜 ") + clip(p1, 18);
    if (name == QLatin1String("delete_file"))      return QStringLiteral("🗑 删 ") + file(p1);
    if (name == QLatin1String("getFunctionCode"))  return QStringLiteral("🔎 看 ") + file(p1) + QLatin1Char('/') + p2;
    if (name == QLatin1String("replaceFunction"))  return QStringLiteral("✏ 改 ") + file(p1) + QLatin1Char('/') + p2;
    if (name == QLatin1String("run_python")) {
        // 只写「试跑一段」的话，连着跑几段根本分不清是哪段 —— 带上一行代码当标识
        QString first;
        for (const QString &ln : p1.split(QLatin1Char('\n'))) {
            if (!ln.trimmed().isEmpty()) { first = ln.trimmed(); break; }
        }
        return first.isEmpty() ? QStringLiteral("▶ py（空代码）")
                               : QStringLiteral("▶ py ") + clip(first, 22);
    }
    if (name == QLatin1String("read_log"))         return QStringLiteral("📜 看日志") + (p1.isEmpty() ? QString() : QLatin1Char(' ') + clip(p1, 14));
    if (name == QLatin1String("sqlite"))           return QStringLiteral("🗃 查库 ") + file(p1);
    if (name == QLatin1String("w_files"))          return QStringLiteral("📄 批量写文件");
    if (name == QLatin1String("pycheck"))          return QStringLiteral("🧾 全目录语法检查");
    if (name == QLatin1String("cmd_conflicts"))    return QStringLiteral("🕸 查指令占用") + (p1.isEmpty() ? QString() : QLatin1Char(' ') + clip(p1, 12));
    if (name == QLatin1String("snapshot"))         return QStringLiteral("📸 快照") + (p1.isEmpty() ? QString() : QLatin1Char(' ') + clip(p1, 12));
    if (name == QLatin1String("text_width"))       return QStringLiteral("📐 算排版");
    if (name == QLatin1String("run_timer"))        return QStringLiteral("⏱ 定时任务") + (p1.isEmpty() ? QString() : QLatin1Char(' ') + clip(p1, 12));
    if (name == QLatin1String("manage_timer") || name == QLatin1String("manage_qa")) {
        QString act = p1.trimmed();
        if (act.isEmpty()) act = o.value(QStringLiteral("action")).toString().trimmed();
        QString ap = p2.trimmed();
        if (ap.isEmpty()) ap = o.value(QStringLiteral("appid")).toVariant().toString().trimmed();
        return (name == QLatin1String("manage_timer") ? QStringLiteral("⏰ 定时 ") : QStringLiteral("💬 问答 "))
             + (act.isEmpty() ? QStringLiteral("管理") : clip(act, 10))
             + (ap.isEmpty() ? QString() : QStringLiteral(" · ") + clip(ap, 12));
    }
    if (name == QLatin1String("exec_cmd"))         return QStringLiteral("⌨ cmd ") + clip(p1, 24);
    if (name == QLatin1String("LoadPlugin"))       return QStringLiteral("🔄 重载插件");
    if (name == QLatin1String("uninstall_Plugin")) return QStringLiteral("⏏ 卸载插件");
    if (name == QLatin1String("testplugin")) {
        const QString tg = o.value(QStringLiteral("p7")).toString().trimmed();
        return QStringLiteral("🧪 测") + (tg.isEmpty() ? QString() : QStringLiteral("[") + clip(tg, 10) + QStringLiteral("]"))
             + QStringLiteral(" ") + clip(p1, 16);
    }
    if (name == QLatin1String("pypip"))            return QStringLiteral("📦 装依赖");
    if (name == QLatin1String("byss"))             return QStringLiteral("🌐 搜 ") + clip(p1, 16);
    if (name == QLatin1String("llwye")) {
        // p2 现在是「让审核模型提取什么」的提示词：标签上带出来，两次打开同一页才分得清
        QString pmt = o.value(QStringLiteral("p2")).toString().trimmed();
        if (pmt.isEmpty()) pmt = o.value(QStringLiteral("prompt")).toString().trimmed();
        if (pmt.isEmpty()) pmt = o.value(QStringLiteral("question")).toString().trimmed();
        if (pmt.isEmpty()) pmt = o.value(QStringLiteral("query")).toString().trimmed();
        return QStringLiteral("🌐 打开 ") + clip(p1, 20)
             + (pmt.isEmpty() ? QString() : QStringLiteral(" · 提取「%1」").arg(clip(pmt, 10)));
    }
    if (name == QLatin1String("loadimg")) {
        static const QRegularExpression reImg(QStringLiteral(R"(\(([^)]+)\))"));
        const auto m = reImg.match(p1);
        const QString n = QFileInfo(m.hasMatch() ? m.captured(1) : p1).fileName();
        return n.isEmpty() ? QStringLiteral("🖼 看图") : QStringLiteral("🖼 看 ") + n;
    }
    return QStringLiteral("🔧 ") + (name.isEmpty() ? QStringLiteral("工具") : name);
}

// 定义在本文件下面（loadimg 用）：从参数里解出本地图片绝对路径。
// addToolChip 要拿它给弹窗取图，所以先声明（static 内部链接，声明/定义都在本文件）。
static QStringList imgPathsFromArg(const QString &arg, const QString &baseDir);
// 定义在本文件下面（工具执行处用）：语义键 → p1/p2…。addToolChip 也要按同一套取「跑的代码」。
static QJsonObject normalizeToolArgs(const QString &name, const QJsonObject &in);

// 执行类工具（run_python / exec_cmd）的内容 → 一条带代码块的消息。
// 手机上看不到电脑上的工具卡片，不把「到底跑了什么」发过去，QQ 那边只能看到一个「试跑一段」。
static QString qqCodeBlockMsg(const QString &head, const QString &body, const QString &lang)
{
    // 代码里自带 ``` 就换 ~~~，否则三反引号提前闭合、后面全变成正文
    const QString fence = body.contains(QStringLiteral("```")) ? QStringLiteral("~~~")
                                                              : QStringLiteral("```");
    // 整条不拆（split=false），所以自己压到 QQ 单条上限以内；超了截断并说明
    const int kMax = 1200;
    QString code = body;
    const bool cut = code.size() > kMax;
    if (cut) code = code.left(kMax);

    QString s = head + QLatin1Char('\n') + fence + lang + QLatin1Char('\n') + code;
    if (cut) s += QStringLiteral("\n…（截断了，完整代码在电脑上的工作台里）");
    s += QLatin1Char('\n') + fence;
    return s;
}

void AppWindow::addToolChip(const QString &name, const QString &args, const QString &result)
{
    if (!m_streamLayout) return;
    if (!m_chipRow || !m_chipFlow) beginChipRow();

    // 图片类工具：点开弹窗时顺带把图显示出来（loadimg 载入的、draw_image 刚生成的）
    QStringList chipImages;
    if (name == QLatin1String("loadimg")) {
        chipImages = imgPathsFromArg(args, m_dir);
    } else if (name == QLatin1String("draw_image")) {
        // 返回形如「已生成图片：assets/xxx.png（...）」，多张时每张各一行；全部收进预览
        static const QRegularExpression reDrawn(QStringLiteral("已生成图片：([^（\\n\\r]+)"));
        for (auto it = reDrawn.globalMatch(result); it.hasNext(); ) {
            const QString full = QFileInfo(QDir(m_dir).filePath(it.next().captured(1).trimmed()))
                                     .absoluteFilePath();
            if (QFileInfo::exists(full) && !chipImages.contains(full)) chipImages << full;
        }
    }
    if (chipImages.size() > 4) chipImages = chipImages.mid(0, 4);

    const bool bad = result.contains(QStringLiteral("错误"))
                  || result.contains(QStringLiteral("失败"))
                  || result.startsWith(QStringLiteral("Error"), Qt::CaseInsensitive);

    // 这一轮写文件 / 改函数留下的行级改动（tools_fun 里算的），取走就清空
    const QString diffHtml = m_diffHtml;
    const QString diffStat = m_diffStat;
    m_diffHtml.clear();
    m_diffStat.clear();

    QString text = chipTextFor(name, args);
    if (!diffStat.isEmpty()) text += QStringLiteral("  ") + diffStat;

    // QQ 转发：把「调了什么」攒起来，轮末合并成一条发出去。
    // 工具**返回的内容不发**（用户明确不要，几千字刷屏没意义）；只有画图成功才把图带走。
    if (m_qqFromQq) {
        m_qqTools << text;
        // 执行类工具不一样：手机上根本看不到卡片，只发「试跑一段」等于什么都没说 ——
        // 把实际跑的 python 代码 / shell 命令用代码块发过去（最多 4 段，防刷屏）。
        if ((name == QLatin1String("run_python") || name == QLatin1String("exec_cmd"))
            && m_qqCode.size() < 4) {
            const QJsonDocument ad = QJsonDocument::fromJson(args.toUtf8());
            const QJsonObject aobj = normalizeToolArgs(name, ad.object());
            QString body = aobj.value(QStringLiteral("p1")).toString().trimmed();
            if (body.isEmpty()) body = aobj.value(QStringLiteral("command")).toString().trimmed();
            if (!body.isEmpty()) {
                m_qqCode << (name == QLatin1String("run_python")
                                 ? qqCodeBlockMsg(QStringLiteral("🐍 跑了这段 python"), body,
                                                  QStringLiteral("python"))
                                 : qqCodeBlockMsg(QStringLiteral("⌨ 跑了这条命令"), body,
                                                  QStringLiteral("bat")));
            }
        }
        if (name == QLatin1String("draw_image") && !chipImages.isEmpty())
            m_qqImages << chipImages;
    }

    QPushButton *chip = new QPushButton(text, m_chipRow);
    chip->setObjectName(bad ? QStringLiteral("chipBad") : QStringLiteral("chip"));
    chip->setCursor(Qt::PointingHandCursor);
    chip->setFocusPolicy(Qt::NoFocus);
    chip->setToolTip(diffHtml.isEmpty() ? result.left(300) : QStringLiteral("点开看改了哪几行"));

    QJsonDocument d = QJsonDocument::fromJson(args.toUtf8());
    const QString prettyArgs = d.isNull() ? args : QString::fromUtf8(d.toJson(QJsonDocument::Indented));

    QString html;
    html += QStringLiteral("<div style='color:#7A5B38; font-size:14px; font-weight:600;'>%1</div>")
                .arg(chipTextFor(name, args).toHtmlEscaped());
    if (!diffStat.isEmpty()) {
        html += QStringLiteral("<div style='color:#8A8172; font-size:12px; margin-bottom:6px;'>%1</div>")
                    .arg(diffStat.toHtmlEscaped());
    }
    html += QStringLiteral("<div style='color:#9A9384; font-size:12px; margin-top:8px;'>参数</div>");
    html += QStringLiteral("<pre style='background:#F7F3EC; color:#3A4048; padding:8px;"
                           " white-space:pre-wrap; font-size:12px;'>%1</pre>")
                .arg(prettyArgs.toHtmlEscaped());
    if (!diffHtml.isEmpty()) {
        html += QStringLiteral("<div style='color:#9A9384; font-size:12px; margin-top:8px;'>改动</div>");
        html += QStringLiteral("<div style='font-size:12px; font-family:Consolas,monospace;'>%1</div>")
                    .arg(diffHtml);
    }
    QString resultHtml = result.toHtmlEscaped();
    html += QStringLiteral("<div style='color:#9A9384; font-size:12px; margin-top:8px;'>返回</div>");
    html += QStringLiteral("<pre style='background:#F7F3EC; color:#3A4048; padding:8px;"
                           " white-space:pre-wrap; font-size:12px;'>%1</pre>")
                .arg(resultHtml);

    connect(chip, &QPushButton::clicked, this, [this, name, html, chipImages]() {
        showDetailDialog(name, html, chipImages);
    });
    m_chipFlow->addWidget(chip);
    // 画完/看完的图直接贴进对话流（不用点开弹窗才看得到）
    if (!chipImages.isEmpty()) addToolImage(chipImages);
    if (zdgd) scrollToBottom();
}

// 每轮请求的用量标签：挂在工具 chip 后面（或收尾正文下面）。
// 显示「消耗-缓存 (N token)」：N = prompt_tokens − cached_tokens，也就是这一轮**没吃到缓存**、
// 按全价重新计的输入 token。哪一轮 N 突然飙到接近输入总量，就说明那一轮的上下文前缀断了
// （system/开头消息被改、压缩裁剪、换账号/接口，或缓存过期）。
void AppWindow::addUsageChip(int promptTok, int cachedTok, int completionTok)
{
    if (!m_streamLayout || promptTok <= 0) return;
    if (!m_chipRow || !m_chipFlow) beginChipRow();

    const int cached = qBound(0, cachedTok, promptTok);
    const int uncached = promptTok - cached;
    const double rate = cached * 100.0 / promptTok;
    const QLocale loc(QLocale::Chinese);

    QPushButton *chip = new QPushButton(
        QStringLiteral("⚡ 消耗-缓存 (%1 token)").arg(loc.toString(uncached)), m_chipRow);
    chip->setObjectName(QStringLiteral("chip"));
    chip->setCursor(Qt::PointingHandCursor);
    chip->setFocusPolicy(Qt::NoFocus);
    chip->setToolTip(
        QStringLiteral("本轮请求用量\n输入 %1 token · 缓存命中 %2（%3%）\n"
                       "消耗-缓存（未命中）%4 token · 补全 %5 token")
            .arg(loc.toString(promptTok), loc.toString(cached),
                 QString::number(rate, 'f', 1),
                 loc.toString(uncached), loc.toString(completionTok)));

    const QString html = QStringLiteral(
        "<div style='color:#7A5B38; font-size:14px; font-weight:600;'>⚡ 本轮请求用量</div>"
        "<div style='color:#333B44; font-size:13px; margin-top:8px; line-height:1.7;'>"
        "输入（prompt） %1 token<br>"
        "缓存命中 %2 token（%3%）<br>"
        "<b>消耗-缓存（未命中） %4 token</b><br>"
        "补全（completion） %5 token</div>"
        "<div style='color:#8A8172; font-size:12px; margin-top:10px; line-height:1.6;'>"
        "消耗-缓存 = prompt_tokens − cached_tokens。<br>"
        "缓存按「前缀」命中：这个数小 = 只有新增的尾巴在重新算；<br>"
        "突然接近输入总量 = 前面某处变了（system/开头消息被改、压缩裁剪、换接口/密钥，或缓存过期）。</div>")
        .arg(loc.toString(promptTok), loc.toString(cached), QString::number(rate, 'f', 1),
             loc.toString(uncached), loc.toString(completionTok));

    connect(chip, &QPushButton::clicked, this, [this, html]() {
        showDetailDialog(QStringLiteral("本轮请求用量"), html);
    });
    m_chipFlow->addWidget(chip);
    if (zdgd) scrollToBottom();
}

// ── 缩略图缓存 ──
// UI 里显示图（对话流 / 工具弹窗）千万别直接喂原图：QLabel 富文本的 <img> 会先把整张图
// **解码出来**再缩到 360 —— 8K 的 PNG 一张几十 MB，界面能停两秒，而且每次重渲染都重来一遍。
// 这里按「路径 + 大小 + 修改时间 + 目标边长」生成一份小图，落在 <exe>/data/thumbs/，
// 第一次生成、之后直接命中缓存（换图/改图哈希变了才会重做）。
// 返回缩略图路径；做不出来就退回原路径（宁可慢一点，也不能把图弄丢）。
static QString thumbFor(const QString &srcIn, int maxSide)
{
    QString src = srcIn;
    if (src.isEmpty() || maxSide <= 0) return srcIn;
    if (src.startsWith(QLatin1String("file://"), Qt::CaseInsensitive))
        src = QUrl(src).toLocalFile();
    if (src.contains(QLatin1String("://"))
        || src.startsWith(QLatin1String("data:"), Qt::CaseInsensitive))
        return srcIn;                                  // 网络图 / 内联图不掺和

    const QFileInfo fi(src);
    if (!fi.exists() || !fi.isFile()) return srcIn;

    const QString key = QStringLiteral("%1|%2|%3|%4")
                            .arg(QDir::toNativeSeparators(fi.absoluteFilePath()))
                            .arg(fi.size())
                            .arg(fi.lastModified().toSecsSinceEpoch())
                            .arg(maxSide);
    const QString stem = QString::fromLatin1(
        QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Md5).toHex().left(20));
    const QString dir = QDir(QCoreApplication::applicationDirPath())
                            .filePath(QStringLiteral("data/thumbs"));
    const QString hit = QDir(dir).filePath(stem + QStringLiteral(".jpg"));
    if (QFileInfo::exists(hit)) return hit;            // 命中缓存

    QImageReader r(src);
    r.setAutoTransform(true);
    const QSize sz = r.size();
    if (!sz.isValid() || sz.width() <= 0 || sz.height() <= 0) return srcIn;
    if (sz.width() <= maxSide && sz.height() <= maxSide) return srcIn;   // 本来就不大，没必要再存一份

    QSize t = sz;
    t.scale(QSize(maxSide, maxSide), Qt::KeepAspectRatio);
    r.setScaledSize(t);                                // JPEG 走 DCT 快速缩放，不用整张解
    QImage im = r.read();
    if (im.isNull()) return srcIn;

    if (im.hasAlphaChannel()) {                        // JPEG 没 alpha，透明区会变黑 → 先铺白底
        QImage flat(im.size(), QImage::Format_RGB32);
        flat.fill(Qt::white);
        QPainter pp(&flat);
        pp.drawImage(0, 0, im);
        pp.end();
        im = flat;
    }
    if (!QDir().mkpath(dir)) return srcIn;
    if (!im.save(hit, "JPG", 85) || !QFileInfo::exists(hit)) return srcIn;
    return hit;
}

// 图片类工具的结果（draw_image 画的、loadimg 看的）直接贴进对话流：
// 以前只有一个「🖼 看 xxx.png」标签，画完想看一眼效果还得点开弹窗。
// 出图走和正文同一条路（<a href="img:.."><img></a> + attachRichLabel），
// 单击图 = 大图预览；多张走 FlowLayout 同一行横排、宽度不够自动换行，最多 4 张。
void AppWindow::addToolImage(const QStringList &images)
{
    if (!m_streamLayout || images.isEmpty()) return;

    QWidget *row = new QWidget(m_streamHost);
    FlowLayout *flow = new FlowLayout(row, 0, 8, 8);     // 横向间距 8 / 换行后纵向间距 8

    // 单张也别大：1 张 180，2 张 140，3 张以上 120 —— 预览只是扫一眼，点开才是原图
    const int kMax = images.size() <= 1 ? 180 : (images.size() == 2 ? 140 : 120);

    int shown = 0;
    for (const QString &p : images) {
        if (shown >= 4) break;
        if (m_shownImgPaths.contains(p)) continue;     // draw_image 画完贴过，loadimg 再看就别重复

        QImageReader r(p);                       // 只读文件头拿尺寸，不解码整张图
        const QSize sz = r.size();
        if (!sz.isValid() || sz.width() <= 0 || sz.height() <= 0) continue;

        int w = sz.width(), h = sz.height();
        if (w > kMax || h > kMax) {
            const double k = qMin(double(kMax) / w, double(kMax) / h);
            w = qMax(1, qRound(w * k));
            h = qMax(1, qRound(h * k));
        }

        // 每张自己一个小竖列：图（边框贴着图，别撑满整行）+ 下方文件名/尺寸
        QWidget *cell = new QWidget(row);
        QVBoxLayout *cv = new QVBoxLayout(cell);
        cv->setContentsMargins(0, 0, 0, 0);
        cv->setSpacing(2);

        // src 用缩略图（最大 480，够 HiDPI 2 倍），href 保留原图 —— 点开才是原尺寸
        // ⚠ 变量别叫 small：rpcndr.h 里 `#define small char`，会变成 QString char。
        const QString url      = QUrl::fromLocalFile(p).toString();
        const QString thumbUrl = QUrl::fromLocalFile(thumbFor(p, 480)).toString();
        QLabel *img = new QLabel(cell);
        img->setTextFormat(Qt::RichText);
        img->setText(QStringLiteral("<a href=\"img:%1\" style=\"text-decoration:none;\">"
                                    "<img src=\"%2\" width=\"%3\" height=\"%4\"></a>")
                         .arg(url.toHtmlEscaped(), thumbUrl.toHtmlEscaped()).arg(w).arg(h));
        img->setStyleSheet(QStringLiteral("background:#FFFFFF; border:1px solid #EFE2D2;"
                                          " border-radius:8px; padding:4px;"));
        img->setAlignment(Qt::AlignCenter);
        img->setFixedSize(w + 12, h + 12);       // 4px padding×2 + 1px border×2，边框只包住图
        img->setCursor(Qt::PointingHandCursor);
        attachRichLabel(img);

        QLabel *cap = new QLabel(QStringLiteral("<span style='color:#9A9384; font-size:11px;'>%1</span>")
                                     .arg(QFileInfo(p).fileName().toHtmlEscaped()), cell);
        cap->setFixedWidth(w + 12);              // 别让长文件名把这一格撑宽
        cap->setToolTip(QStringLiteral("%1　%2×%3")
                            .arg(QFileInfo(p).fileName()).arg(sz.width()).arg(sz.height()));
        cv->addWidget(img, 0, Qt::AlignLeft);
        cv->addWidget(cap, 0, Qt::AlignLeft);
        flow->addWidget(cell);
        m_shownImgPaths.insert(p);
        ++shown;
    }

    if (shown == 0) { row->deleteLater(); return; }

    m_streamLayout->insertWidget(m_streamLayout->count() - 1, row);
    m_chipRow = nullptr;                         // 图之后再来标签就另起一行
    m_chipFlow = nullptr;
    m_liveLabel = nullptr;
    if (zdgd) scrollToBottom();
}

// 行级 diff：剥掉相同的前缀行 / 后缀行，中间不同的一段逐行标 -/+
// 够用就行 —— 目的只是让用户一眼看出「改了哪几行、删了哪几行」。
// ── 改动安全网（edit_lines / edit_file / w_file 共用）──────────────────────────
// 起因：模型拿「旧的 read_file 行号」去改已经变长的文件，工具照改不误 →
// 一次错位之后每次都在错位的基础上改，最后两个 return、半截 tech_menu。
// 这里三件事：① 给行号改动做内容校验（p4）；② 每次改完把「+几行 −几行 @哪行」
// 和「def/class 少了谁」直接写进**返回值**（模型自己就能看见改坏了）；③ 找不到原文时
// 给最相似的那几行，别只回一句「找不到」。

// 文件里的 def / class 名字（顶层和类方法都算）。只认行首（含缩进），不碰字符串里的。
static QStringList pyStructNames(const QString &text)
{
    static const QRegularExpression re(
        QStringLiteral("^[ \\t]*(?:async[ \\t]+)?(?:def|class)[ \\t]+([A-Za-z_][A-Za-z0-9_]*)"),
        QRegularExpression::MultilineOption);
    QStringList names;
    auto it = re.globalMatch(text);
    while (it.hasNext()) names << it.next().captured(1);
    return names;
}

// 改前 → 改后的结构差异。返回空 = 没变（或者只是顺序变）。
static QString structDelta(const QString &oldText, const QString &newText)
{
    if (oldText == newText) return QString();
    const QStringList a = pyStructNames(oldText);
    const QStringList b = pyStructNames(newText);
    if (a == b) return QString();

    QStringList gone, add;
    for (const QString &n : std::as_const(a))
        if (!b.contains(n) && !gone.contains(n)) gone << n;
    for (const QString &n : std::as_const(b))
        if (!a.contains(n) && !add.contains(n)) add << n;
    if (gone.isEmpty() && add.isEmpty()) return QString();

    QString s;
    if (!gone.isEmpty())
        s += QStringLiteral("少了 %1 个 def/class（%2）")
                 .arg(gone.size()).arg(gone.mid(0, 6).join(QStringLiteral("、")));
    if (!add.isEmpty()) {
        if (!s.isEmpty()) s += QStringLiteral("，");
        s += QStringLiteral("多了 %1 个（%2）")
                 .arg(add.size()).arg(add.mid(0, 6).join(QStringLiteral("、")));
    }
    return s;
}

// 第 lineNo 行附近原样抄几行（1 基），给「行号对不上」的报错当证据。
static QString aroundLines(const QStringList &lines, int lineNo, int radius = 2)
{
    const int from = qMax(1, lineNo - radius);
    const int to   = qMin(lines.size(), lineNo + radius);
    QStringList out;
    for (int i = from; i <= to; ++i)
        out << QStringLiteral("%1| %2").arg(i, 4).arg(lines.at(i - 1).left(160));
    return out.join(QLatin1Char('\n'));
}

// 找不到原文时：在文件里挑一行「开头最像」的，连上下文一起回去。
static QString nearestSnippet(const QString &text, const QString &needle, int *outLine = nullptr)
{
    QStringList want;
    for (const QString &w : needle.split(QLatin1Char('\n')))
        if (!w.trimmed().isEmpty()) want << w.trimmed();
    if (want.isEmpty()) return QString();
    const QString probe = want.first();

    const QStringList lines = text.split(QLatin1Char('\n'));
    int best = -1;
    double bestScore = 0.0;
    for (int i = 0; i < lines.size(); ++i) {
        const QString ln = lines.at(i).trimmed();
        if (ln.isEmpty()) continue;
        const int m = qMin(ln.size(), probe.size());
        int p = 0;
        while (p < m && ln.at(p) == probe.at(p)) ++p;      // 公共前缀
        // 前缀占比 + 长度接近度，避免「空行/短短一句」被选中
        const double score = double(p) / double(qMax(1, probe.size()));
        if (score > bestScore) { bestScore = score; best = i; }
    }
    if (best < 0 || bestScore < 0.5) return QString();
    if (outLine) *outLine = best + 1;
    const int from = qMax(1, best + 1 - 1);
    const int to   = qMin(lines.size(), best + 1 + qMax(2, want.size()));
    QStringList out;
    for (int i = from; i <= to; ++i)
        out << QStringLiteral("%1| %2").arg(i, 4).arg(lines.at(i - 1).left(160));
    return out.join(QLatin1Char('\n'));
}

// 把「+几行 −几行 @哪行」和「结构少了谁」拼到工具返回值末尾 —— 模型看到的和你看到的一样。
static QString changeBrief(const QString &stat, const QString &oldText, const QString &newText)
{
    QString s;
    if (!stat.isEmpty()) s += QStringLiteral("（") + stat + QStringLiteral("）");
    const QString sd = structDelta(oldText, newText);
    if (!sd.isEmpty()) s += QStringLiteral("；⚠ 结构变化：") + sd;
    return s;
}

void AppWindow::buildLineDiff(const QString &oldText, const QString &newText,
                              QString *html, QString *stat)
{
    if (html) html->clear();
    if (stat) stat->clear();

    QStringList a = oldText.split(QLatin1Char('\n'));
    QStringList b = newText.split(QLatin1Char('\n'));
    if (a.size() == 1 && a.first().isEmpty()) a.clear();
    if (b.size() == 1 && b.first().isEmpty()) b.clear();

    if (a == b) return;                     // 内容没变，什么都不标

    int pre = 0;
    while (pre < a.size() && pre < b.size() && a.at(pre) == b.at(pre)) ++pre;

    int suf = 0;
    while (suf < a.size() - pre && suf < b.size() - pre
           && a.at(a.size() - 1 - suf) == b.at(b.size() - 1 - suf)) ++suf;

    const QStringList oldMid = a.mid(pre, a.size() - pre - suf);
    const QStringList newMid = b.mid(pre, b.size() - pre - suf);

    const int firstLine = pre + 1;          // 从第几行开始变（1 基）
    if (stat) {
        *stat = QStringLiteral("@L%1  +%2 −%3").arg(firstLine).arg(newMid.size()).arg(oldMid.size());
    }
    if (!html) return;

    const int kMax = 300;                   // 一次最多画 300 行，再多就折叠
    int shown = 0;
    auto addLine = [&](const QString &mark, const QString &line, const QString &bg, const QString &fg) {
        if (shown >= kMax) { ++shown; return; }
        html->append(QStringLiteral("<div style='background:%1; color:%2; padding:1px 6px;'>%3 %4</div>")
                         .arg(bg, fg, mark, line.toHtmlEscaped().isEmpty() ? QStringLiteral("&nbsp;")
                                                                           : line.toHtmlEscaped()));
        ++shown;
    };
    for (const QString &line : oldMid) addLine(QStringLiteral("−"), line, QStringLiteral("#FDECEC"), QStringLiteral("#A33A3A"));
    for (const QString &line : newMid) addLine(QStringLiteral("+"), line, QStringLiteral("#EAF7EE"), QStringLiteral("#1F6B3B"));
    if (shown > kMax) {
        html->append(QStringLiteral("<div style='color:#9A9384; padding:1px 6px;'>… 另外还有 %1 行</div>")
                         .arg(shown - kMax));
    }
}

// 把图片**本体**复制进剪贴板（不是复制路径）。聊天框里右键 → 复制图片就走这里。
// 同时塞 image + 本地文件 url：QQ/微信按位图收，资源管理器/Word 按文件收，两边都能粘。
// 只给 image 的话资源管理器粘不出来；只给 url 的话聊天软件又不认。
static bool copyImageToClipboard(const QString &pathIn)
{
    QString path = pathIn;
    if (path.startsWith(QLatin1String("img:"), Qt::CaseInsensitive)) path = path.mid(4);
    if (path.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) path = QUrl(path).toLocalFile();

    const QImage img(path);
    if (img.isNull()) return false;

    QMimeData *md = new QMimeData;            // 所有权交给剪贴板，自己别 delete
    md->setImageData(img);
    md->setUrls({ QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath()) });
    QApplication::clipboard()->setMimeData(md);
    return true;
}

void AppWindow::showDetailDialog(const QString &title, const QString &html, const QStringList &images)
{
    QDialog dlg(this);
    dlg.setWindowTitle(title);
    dlg.resize(800, 560);

    QVBoxLayout *v = new QVBoxLayout(&dlg);

    // 图片类工具（loadimg / draw_image）：先把图亮出来。
    // 以前点开只有一段「已把 N 张图片载入上下文」的文字，想确认到底载的是哪张图
    // 还得自己去目录里翻 —— 这里直接把图贴在弹窗顶上（最多 4 张，缩略显示，原图不放大）。
    QStringList shownImgs;
    for (const QString &p : images) {
        if (shownImgs.size() >= 4) break;
        // 只读文件头判断能不能开，别为了「这条路是不是破图」把整张 8K 解出来
        if (!QImageReader(p).size().isValid()) continue;
        shownImgs << p;
    }
    if (!shownImgs.isEmpty()) {
        QScrollArea *sc = new QScrollArea(&dlg);
        sc->setWidgetResizable(true);
        sc->setFrameShape(QFrame::NoFrame);
        sc->setMaximumHeight(shownImgs.size() > 1 ? 380 : 420);   // 多张时窗口别长成一根竹竿
        QWidget *box = new QWidget;
        QVBoxLayout *bv = new QVBoxLayout(box);
        bv->setContentsMargins(0, 0, 0, 0);
        bv->setSpacing(8);
        for (const QString &p : std::as_const(shownImgs)) {
            // setScaledSize 之后只解出小图（JPEG 更快）；以前 QImage(p) 是先整张解再 scaled，
            // 一张 8K 图弹窗要愣两秒。
            QImageReader rr(p);
            rr.setAutoTransform(true);
            const QSize osz = rr.size();                 // 原图尺寸：只读头，用来写标题
            QSize t = osz;
            t.scale(760, 360, Qt::KeepAspectRatio);
            if (t.width() < osz.width() || t.height() < osz.height()) rr.setScaledSize(t);
            const QImage im = rr.read();
            if (im.isNull()) continue;
            const QPixmap px = QPixmap::fromImage(im);
            QLabel *cap = new QLabel(QStringLiteral("<span style='color:#8A8172; font-size:12px;'>%1　%2×%3</span>")
                                         .arg(QFileInfo(p).fileName().toHtmlEscaped())
                                         .arg(osz.width()).arg(osz.height()), box);
            QLabel *lb = new QLabel(box);
            lb->setPixmap(px);
            lb->setAlignment(Qt::AlignCenter);
            lb->setToolTip(QStringLiteral("原图：%1\n%2×%3").arg(p).arg(osz.width()).arg(osz.height()));
            lb->setCursor(Qt::PointingHandCursor);
            lb->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(lb, &QWidget::customContextMenuRequested, &dlg, [&dlg, lb, p](const QPoint &pos) {
                QMenu m(&dlg);
                m.addAction(QStringLiteral("📋 复制图片"), [p]() { copyImageToClipboard(p); });
                m.addAction(QStringLiteral("📂 打开所在文件夹"), [p]() {
                    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(p).absolutePath()));
                });
                m.exec(lb->mapToGlobal(pos));
            });
            bv->addWidget(cap);
            bv->addWidget(lb);
        }
        bv->addStretch(1);
        sc->setWidget(box);
        v->addWidget(sc);
    }

    QTextBrowser *tb = new QTextBrowser(&dlg);
    tb->setHtml(html);
    tb->setOpenExternalLinks(true);
    QFont f(QStringLiteral("Microsoft YaHei UI"));
    f.setPointSize(9);
    tb->setFont(f);
    v->addWidget(tb, 1);

    QHBoxLayout *h = new QHBoxLayout;
    QPushButton *copy = new QPushButton(QStringLiteral("复制"), &dlg);
    QPushButton *close = new QPushButton(QStringLiteral("关闭"), &dlg);
    connect(copy, &QPushButton::clicked, &dlg, [tb]() {
        QApplication::clipboard()->setText(tb->toPlainText());
    });
    connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);
    h->addStretch(1);
    h->addWidget(copy);
    h->addWidget(close);
    v->addLayout(h);

    dlg.exec();
}

// ══════════════════ 代码备份（内置快照，像 git 但不用装 git）══════════════════
// 存放：<exe>/data/ai_backups/<插件名>_<路径哈希>/
//   ├ objects/<sha1前2位>/<sha1>      ← 文件内容只存一份（按内容寻址）
//   └ <yyyyMMdd-HHmmss>/manifest.json ← 每版只有清单：p=相对路径 s=大小 h=内容哈希
// 以前每版都把整个目录复制一份，20 版 = 20 份完全相同的图片/字体；
// 现在同一份内容只落一次盘，没改过的文件新版本只是清单里多一行。
// 老版本目录（整份拷贝、manifest 里没有 h）仍然能读/对比/回滚。
// 插件目录里**不加任何文件**（发布包干净）。
// 跳过：__pycache__ / .git / node_modules / *.pyc / *.log / ai对话.json / >32MB 的大文件。
static bool backupSkipName(const QString &name)
{
    const QString l = name.toLower();
    return l == QLatin1String("__pycache__") || l == QLatin1String(".git")
        || l == QLatin1String("node_modules")   || l == QLatin1String(".idea")
        || l == QLatin1String(".vscode")        || l == QLatin1String(".ai_backup");
}

static bool backupSkipRel(const QString &rel, qint64 size)
{
    const QString l = rel.toLower();
    const QStringList segs = l.split(QLatin1Char('/'));
    for (const QString &s : segs)
        if (backupSkipName(s)) return true;
    if (l.endsWith(QStringLiteral(".pyc")) || l.endsWith(QStringLiteral(".log"))
        || l.endsWith(QStringLiteral(".tmp")) || l.endsWith(QStringLiteral(".bak")))
        return true;
    // 会话存档 + 压缩前的完整历史：都是几 MB 的上下文副本，别进代码备份
    if (l.startsWith(QStringLiteral("ai对话")) && l.endsWith(QStringLiteral(".json"))) return true;
    if (size > 32LL * 1024 * 1024) return true;
    return false;
}

// 扫一遍插件目录：返回相对路径（正斜杠）+ 大小
static void backupScan(const QString &dir, QStringList *rels, QVector<qint64> *sizes)
{
    if (rels) rels->clear();
    if (sizes) sizes->clear();
    QDir root(dir);
    QDirIterator it(dir, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString p = it.next();
        const QFileInfo fi = it.fileInfo();
        const QString rel = root.relativeFilePath(p).replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (backupSkipRel(rel, fi.size())) continue;
        if (rels)  rels->append(rel);
        if (sizes) sizes->append(fi.size());
    }
}

// 读一版的清单。参数是 versions/*.json；传目录也认（老结构兼容，读目录里的 manifest.json）
static QJsonObject backupReadManifest(const QString &verFile)
{
    QString path = verFile;
    if (QFileInfo(path).isDir()) path += QStringLiteral("/manifest.json");
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QJsonObject();
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    return o;
}

// 文件内容 SHA1（分块读：单个文件最大 32MB，别一口气塞内存）
static QString backupHashFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QString();
    QCryptographicHash h(QCryptographicHash::Sha1);
    while (!f.atEnd()) {
        const QByteArray chunk = f.read(1 << 20);
        if (chunk.isEmpty()) break;
        h.addData(chunk);
    }
    f.close();
    return QString::fromLatin1(h.result().toHex());
}

// 对象池里某个内容哈希的落盘位置
static QString backupObjPath(const QString &root, const QString &hash)
{
    return root + QStringLiteral("/objects/") + hash.left(2) + QLatin1Char('/') + hash;
}

// 一版里某个文件的实际内容：去对象池按哈希取（对象名就是内容哈希，天然不冲突）。
// 老格式（清单里没有 h、实体在版本目录里）由 backupMigrate 一次性搬进对象池，这里不再兜。
static QString backupFileSrc(const QString &root, const QString &hash)
{
    if (hash.isEmpty()) return QString();
    return backupObjPath(root, hash);
}

// 版本清单放在 <root>/versions/<时间戳>.json —— **一版一个 json**。
// 目录层面只有两个子目录：objects（全部内容，一份只存一次）+ versions（全部清单）。
static QString backupVersionsDir(const QString &root)
{
    return root + QStringLiteral("/versions");
}

// 版本清单文件列表（升序 = 时间序）
static QStringList backupVersionFiles(const QString &root)
{
    QStringList out;
    const QDir vd(backupVersionsDir(root));
    const QStringList names = vd.entryList(QStringList() << QStringLiteral("*.json"),
                                           QDir::Files, QDir::Name);
    for (const QString &n : names) out << vd.filePath(n);
    return out;
}

// 老结构迁移（只会真干活一次）：
//   <root>/<时间戳>/ 里要么是「整份拷贝 + manifest.json」（改造前，图片每版都存一份），
//   要么只有一份 manifest.json（上一代）。
// 两种都收成 versions/<时间戳>.json；目录里的实际文件按内容哈希搬进 objects（已有就跳过），
// 写成功才删目录 —— 半路出错就原地留着，下次再试，绝不先删后拷。
static void backupMigrate(const QString &root)
{
    if (!QDir(root).exists()) return;

    const QString verRoot = backupVersionsDir(root);
    const QStringList dirs = QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &d : dirs) {
        if (d == QLatin1String("objects") || d == QLatin1String("versions")) continue;

        const QString dir = root + QLatin1Char('/') + d;
        QJsonObject o = backupReadManifest(dir);
        if (o.isEmpty()) continue;               // 不认识的目录原样留着，不瞎删

        bool fatal = false;
        QJsonArray out;
        const QJsonArray files = o.value(QStringLiteral("files")).toArray();
        for (const QJsonValue &fv : files) {
            QJsonObject fo = fv.toObject();
            const QString rel = fo.value(QStringLiteral("p")).toString();
            if (rel.isEmpty()) continue;

            QString h = fo.value(QStringLiteral("h")).toString();
            if (h.isEmpty()) {
                // 老格式：实体就在版本目录里，算一次哈希搬进对象池
                const QString src = dir + QLatin1Char('/') + rel;
                if (!QFileInfo::exists(src)) { fatal = true; break; }   // 缺文件 → 这版先别动
                h = backupHashFile(src);
                if (h.isEmpty()) { fatal = true; break; }

                const QString obj = backupObjPath(root, h);
                if (!QFileInfo::exists(obj)) {
                    QDir().mkpath(QFileInfo(obj).absolutePath());
                    const QString tmp = obj + QStringLiteral(".part");
                    QFile::remove(tmp);
                    if (!QFile::copy(src, tmp)
                        || (!QFile::rename(tmp, obj) && !QFileInfo::exists(obj))) {
                        QFile::remove(tmp);
                        fatal = true;
                        break;
                    }
                    QFile::remove(tmp);
                }
                fo[QStringLiteral("h")] = h;
            }
            out.append(fo);
        }
        if (fatal) continue;

        o[QStringLiteral("files")] = out;
        QDir().mkpath(verRoot);
        const QString target = verRoot + QLatin1Char('/') + d + QStringLiteral(".json");
        W_file(target, QJsonDocument(o).toJson(QJsonDocument::Indented));
        if (!QFileInfo::exists(target)) continue;    // 清单没写成功就别删原件

        // 删之前再核一遍：目录里要是有清单没列到的文件（老快照不完整 / 混进别的东西），
        // 这份就别动，宁可留一份冗余，也不能把用户的代码删掉。
        QSet<QString> listed;
        for (const QJsonValue &fv : std::as_const(out))
            listed.insert(fv.toObject().value(QStringLiteral("p")).toString());
        bool extra = false;
        QDirIterator chk(dir, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (chk.hasNext()) {
            const QString p = chk.next();
            const QString r = QDir(dir).relativeFilePath(p).replace(QLatin1Char('\\'), QLatin1Char('/'));
            if (r == QLatin1String("manifest.json")) continue;
            if (listed.contains(r)) continue;
            if (backupSkipRel(r, chk.fileInfo().size())) continue;
            extra = true;
            break;
        }
        if (extra) continue;
        QDir(dir).removeRecursively();
    }
}

static QString backupSizeText(qint64 n)
{
    if (n < 1024) return QStringLiteral("%1 B").arg(n);
    if (n < 1024 * 1024) return QStringLiteral("%1 KB").arg(n / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 MB").arg(n / 1048576.0, 0, 'f', 1);
}

QString AppWindow::backupsRoot(const QString &dir)
{
    QString key = QDir::cleanPath(dir);
    key.replace(QLatin1Char('\\'), QLatin1Char('/'));

    QString name = QFileInfo(QDir::cleanPath(dir)).fileName();
    if (name.isEmpty()) name = QStringLiteral("plugin");
    name.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));

    return QCoreApplication::applicationDirPath()
         + QStringLiteral("/data/ai_backups/") + name
         + QLatin1Char('_') + QString::number(qHash(key.toLower()), 16);
}

QString AppWindow::backupSigOf(const QString &dir)
{
    QStringList rels;
    QVector<qint64> sizes;
    backupScan(dir, &rels, &sizes);

    const QDir root(dir);
    QStringList parts;
    parts.reserve(rels.size());
    for (int i = 0; i < rels.size(); ++i) {
        const QFileInfo fi(root.filePath(rels[i]));
        parts << QStringLiteral("%1|%2|%3").arg(rels[i]).arg(sizes[i])
                                                   .arg(fi.lastModified().toMSecsSinceEpoch());
    }
    parts.sort();
    return QString::number(qHash(parts.join(QLatin1Char('\n'))), 16);
}

void AppWindow::makeBackup(const QString &reason, bool autoSnap)
{
    if (m_dir.isEmpty() || !QDir(m_dir).exists()) return;

    const QString root = backupsRoot(m_dir);
    if (!QDir().mkpath(root)) return;
    QDir().mkpath(backupVersionsDir(root));
    // 老结构（每版一个目录、里面整份拷贝）先收进新结构，之后目录里只会有 objects + versions
    backupMigrate(root);

    const QString sig = backupSigOf(m_dir);

    // 已有版本（versions/*.json，文件名就是时间戳，字典序 = 时间序）
    QStringList vers = backupVersionFiles(root);
    if (!vers.isEmpty()) {
        // 自动备份：和最新一版内容一模一样就不建，免得每轮闲聊都刷一条
        const QJsonObject last = backupReadManifest(vers.last());
        if (autoSnap && last.value(QStringLiteral("sig")).toString() == sig) return;
    }

    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    QString verFile = backupVersionsDir(root) + QLatin1Char('/') + stamp + QStringLiteral(".json");
    for (int n = 2; QFileInfo::exists(verFile); ++n)       // 同一秒存两次
        verFile = backupVersionsDir(root) + QLatin1Char('/') + stamp
                + QStringLiteral("-%1.json").arg(n);

    QStringList rels;
    QVector<qint64> sizes;
    backupScan(m_dir, &rels, &sizes);

    const QDir src(m_dir);
    QJsonArray files, failed;
    qint64 total = 0;

    // 上一版清单：size + 修改时间都没变的文件直接复用哈希，
    // 免得每轮对话结束都把几十 MB 的图片从头读一遍算 SHA1。
    QHash<QString, QPair<qint64, QString>> prevH;      // rel -> (mtimeMs, hash)
    if (!vers.isEmpty()) {
        const QJsonArray pfs = backupReadManifest(vers.last())
                                   .value(QStringLiteral("files")).toArray();
        for (const QJsonValue &fv : pfs) {
            const QJsonObject fo = fv.toObject();
            const QString h = fo.value(QStringLiteral("h")).toString();
            if (h.isEmpty()) continue;
            prevH.insert(fo.value(QStringLiteral("p")).toString(),
                         qMakePair(static_cast<qint64>(fo.value(QStringLiteral("t")).toDouble()), h));
        }
    }

    for (int i = 0; i < rels.size(); ++i) {
        const QString rel = rels[i];
        const QString srcPath = src.filePath(rel);
        const QFileInfo sfi(srcPath);
        const qint64 mt = sfi.lastModified().toMSecsSinceEpoch();

        // 按内容寻址：同样的文件（图片/字体/资源）整棵历史里只落一次盘
        QString hash;
        const auto pi = prevH.constFind(rel);
        if (pi != prevH.constEnd() && pi->first == mt && sfi.size() == sizes[i])
            hash = pi->second;                          // 上一版算过，内容没动
        else
            hash = backupHashFile(srcPath);
        if (hash.isEmpty()) { failed.append(rel); continue; }

        const QString objPath = backupObjPath(root, hash);
        if (!QFileInfo::exists(objPath)) {
            QDir().mkpath(QFileInfo(objPath).absolutePath());
            // 先写 .part 再改名：中途失败不会留下半截对象被当成"已存好"
            const QString tmp = objPath + QStringLiteral(".part");
            QFile::remove(tmp);
            if (!QFile::copy(srcPath, tmp) || (!QFile::rename(tmp, objPath) && !QFileInfo::exists(objPath))) {
                QFile::remove(tmp);
                failed.append(rel);
                continue;
            }
            QFile::remove(tmp);
        }

        QJsonObject fo;
        fo[QStringLiteral("p")] = rel;
        fo[QStringLiteral("s")] = sizes[i];
        fo[QStringLiteral("h")] = hash;
        fo[QStringLiteral("t")] = static_cast<double>(mt);
        files.append(fo);
        total += sizes[i];
    }

    QJsonObject man;
    man[QStringLiteral("time")]   = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    man[QStringLiteral("dir")]    = m_dir;
    man[QStringLiteral("reason")] = reason;
    man[QStringLiteral("auto")]   = autoSnap;
    man[QStringLiteral("sig")]    = sig;
    man[QStringLiteral("bytes")]  = total;
    man[QStringLiteral("files")]  = files;
    if (!failed.isEmpty()) man[QStringLiteral("failed")] = failed;
    W_file(verFile, QJsonDocument(man).toJson(QJsonDocument::Indented));

    // 留最近 20 版，再多删最旧的（只删 json；它的对象由下面的 GC 收）
    const int kKeep = 20;
    vers = backupVersionFiles(root);
    while (vers.size() > kKeep)
        QFile::remove(vers.takeFirst());

    // 对象池 GC：删掉已经没有任何版本引用的对象（否则删旧版只删了清单，实体还占着盘）
    {
        QSet<QString> used;
        const QStringList allVers = backupVersionFiles(root);
        for (const QString &d : allVers) {
            const QJsonArray fs = backupReadManifest(d)
                                      .value(QStringLiteral("files")).toArray();
            for (const QJsonValue &fv : fs) {
                const QString h = fv.toObject().value(QStringLiteral("h")).toString();
                if (!h.isEmpty()) used.insert(h);
            }
        }
        QDirIterator oi(root + QStringLiteral("/objects"), QDir::Files, QDirIterator::Subdirectories);
        while (oi.hasNext()) {
            const QString p = oi.next();
            if (!used.contains(QFileInfo(p).fileName())) QFile::remove(p);
        }
    }
}

// 把某个版本覆盖回插件目录：按清单里的 h 去对象池取内容，写到 rel 那个路径。
// deleteExtra=true 时，快照里没有的文件也删掉。
static bool backupRestore(const QString &root, const QString &targetDir, const QString &verFile,
                          bool deleteExtra, QString *err, int *restored)
{
    const QJsonObject m = backupReadManifest(verFile);
    if (m.isEmpty()) {
        if (err) *err = QStringLiteral("这一版的清单（json）读不了");
        return false;
    }

    QStringList failed;
    QSet<QString> wanted;
    const QJsonArray files = m.value(QStringLiteral("files")).toArray();
    int ok = 0;
    for (const QJsonValue &v : files) {
        const QJsonObject fo = v.toObject();
        const QString rel = fo.value(QStringLiteral("p")).toString();
        if (rel.isEmpty()) continue;
        wanted.insert(rel);

        // 清单里的 h = 内容哈希 → 对象池里那份就是原文，写到 rel 这个路径
        const QString src = backupFileSrc(root, fo.value(QStringLiteral("h")).toString());
        const QString dst = QDir(targetDir).filePath(rel);
        if (!QFileInfo::exists(src)) { failed << rel; continue; }

        QDir().mkpath(QFileInfo(dst).absolutePath());
        if (QFileInfo::exists(dst) && !QFile::remove(dst)) { failed << rel; continue; }
        if (QFile::copy(src, dst)) ++ok;
        else failed << rel;
    }

    if (deleteExtra) {
        QStringList rels;
        QVector<qint64> sizes;
        backupScan(targetDir, &rels, &sizes);
        for (const QString &rel : std::as_const(rels)) {
            if (wanted.contains(rel)) continue;
            QFile::remove(QDir(targetDir).filePath(rel));     // 快照里没有 = 后来新加的
        }
    }

    if (restored) *restored = ok;
    if (!failed.isEmpty()) {
        if (err) *err = QStringLiteral("%1 个文件没写回去：%2")
                            .arg(failed.size()).arg(failed.mid(0, 8).join(QStringLiteral("、")));
        return false;
    }
    return true;
}

void AppWindow::showBackupDialog()
{
    if (m_dir.isEmpty() || !QDir(m_dir).exists()) {
        QMessageBox::information(this, QStringLiteral("还没打开插件"),
                                 QStringLiteral("先点「打开文件夹」选一个插件目录，再来看备份。"));
        return;
    }

    const QString root = backupsRoot(m_dir);
    QDir().mkpath(root);
    // 打开面板就把老结构（每版一个目录）收成 versions/*.json，否则列表里看不到历史
    QDir().mkpath(backupVersionsDir(root));
    backupMigrate(root);

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("代码备份 · %1")
                           .arg(QFileInfo(QDir::cleanPath(m_dir)).fileName()));
    dlg.resize(900, 600);

    QVBoxLayout *v = new QVBoxLayout(&dlg);
    v->setContentsMargins(12, 12, 12, 12);
    v->setSpacing(8);

    QLabel *tip = new QLabel(QStringLiteral(
        "每轮对话结束自动存一版（内容没变就不存）。备份放在 data/ai_backups，插件目录里不会多出文件。\n"
        "结构：objects/ 放全部内容（同一份文件只存一次，图片/字体/资源不会每版重复拷贝）；\n"
        "versions/ 每版一个 json，里面只记「哪个文件用哪份内容」。回滚就是照这份 json 从 objects 取回来。\n"
        "回滚前会先把当前状态再存一版，所以不会丢东西。"), &dlg);
    tip->setStyleSheet(QStringLiteral("color:#8A8172;"));
    v->addWidget(tip);

    QHBoxLayout *body = new QHBoxLayout;
    body->setSpacing(10);

    QListWidget *list = new QListWidget(&dlg);
    list->setMinimumWidth(240);
    list->setMaximumWidth(300);
    list->setFrameShape(QFrame::StyledPanel);

    QTextBrowser *view = new QTextBrowser(&dlg);
    view->setOpenExternalLinks(false);
    QFont vf(QStringLiteral("Microsoft YaHei UI"));
    vf.setPointSize(9);
    view->setFont(vf);

    body->addWidget(list);
    body->addWidget(view, 1);
    v->addLayout(body, 1);

    QHBoxLayout *btns = new QHBoxLayout;
    QPushButton *snapBtn    = new QPushButton(QStringLiteral("立即备份"), &dlg);
    QPushButton *diffBtn    = new QPushButton(QStringLiteral("对比当前"), &dlg);
    QPushButton *restoreBtn = new QPushButton(QStringLiteral("回滚到这一版"), &dlg);
    QPushButton *openDirBtn = new QPushButton(QStringLiteral("打开备份文件夹"), &dlg);
    QPushButton *closeBtn   = new QPushButton(QStringLiteral("关闭"), &dlg);
    btns->addWidget(snapBtn);
    btns->addWidget(diffBtn);
    btns->addStretch(1);
    btns->addWidget(restoreBtn);
    btns->addWidget(openDirBtn);
    btns->addWidget(closeBtn);
    v->addLayout(btns);

    // 选中版本的 json（空 = 没选）
    auto curVer = [list]() -> QString {
        auto *it = list->currentItem();
        return it ? it->data(Qt::UserRole).toString() : QString();
    };

    // 右侧：这版的文件清单
    auto showManifest = [view](const QString &verFile) {
        const QJsonObject m = backupReadManifest(verFile);
        if (m.isEmpty()) { view->setHtml(QStringLiteral("<p>这一版读不出来。</p>")); return; }

        QString html = QStringLiteral("<div style='font-size:10pt;'>");
        html += QStringLiteral("<p><b>%1</b><br>%2</p>")
                    .arg(m.value(QStringLiteral("time")).toString().toHtmlEscaped(),
                         m.value(QStringLiteral("reason")).toString().toHtmlEscaped());
        html += QStringLiteral("<p style='color:#8A8172;'>目录：%1<br>共 %2 个文件 · %3</p>")
                    .arg(QDir::toNativeSeparators(m.value(QStringLiteral("dir")).toString()).toHtmlEscaped(),
                         QString::number(m.value(QStringLiteral("files")).toArray().size()),
                         backupSizeText(static_cast<qint64>(m.value(QStringLiteral("bytes")).toDouble())));
        html += QStringLiteral("<hr><table width='100%' cellspacing='0' cellpadding='3'>");
        const QJsonArray files = m.value(QStringLiteral("files")).toArray();
        int shown = 0;
        for (const QJsonValue &fv : files) {
            if (shown++ >= 300) { html += QStringLiteral("<tr><td>…还有 %1 个</td></tr>").arg(files.size() - 300); break; }
            const QJsonObject fo = fv.toObject();
            html += QStringLiteral("<tr><td>%1</td><td align='right' style='color:#8A8172;'>%2</td></tr>")
                        .arg(fo.value(QStringLiteral("p")).toString().toHtmlEscaped(),
                             backupSizeText(static_cast<qint64>(fo.value(QStringLiteral("s")).toDouble())));
        }
        html += QStringLiteral("</table></div>");
        view->setHtml(html);
    };

    // 重建版本列表（versions/*.json，文件名 = 时间戳）
    auto reload = [&]() {
        const QString keep = curVer();
        list->clear();
        QStringList vers = backupVersionFiles(root);
        std::reverse(vers.begin(), vers.end());             // 最新的排最上面
        for (const QString &vf : std::as_const(vers)) {
            const QJsonObject m = backupReadManifest(vf);
            if (m.isEmpty()) continue;

            const QString t = m.value(QStringLiteral("time")).toString();
            const QString when = t.size() >= 16 ? t.mid(5, 11) : t;      // MM-dd HH:mm
            const int n = m.value(QStringLiteral("files")).toArray().size();
            auto *it = new QListWidgetItem(
                QStringLiteral("%1  %2 · %3 文件")
                    .arg(when,
                         m.value(QStringLiteral("auto")).toBool() ? QStringLiteral("自动")
                                                                  : QStringLiteral("手动"),
                         QString::number(n)),
                list);
            it->setData(Qt::UserRole, vf);
            it->setToolTip(QStringLiteral("%1\n%2")
                               .arg(t, m.value(QStringLiteral("reason")).toString()));
            if (vf == keep) list->setCurrentItem(it);
        }
        if (!list->currentItem() && list->count() > 0) list->setCurrentRow(0);
        if (list->count() == 0) {
            view->setHtml(QStringLiteral("<p style='color:#8A8172;'>还没有备份。点「立即备份」存一版，"
                                         "以后每轮对话结束也会自动存。</p>"));
        }
    };

    auto syncButtons = [&]() {
        const bool has = !curVer().isEmpty();
        diffBtn->setEnabled(has);
        restoreBtn->setEnabled(has);
    };

    connect(list, &QListWidget::currentRowChanged, &dlg, [&](int) {
        const QString vd = curVer();
        if (vd.isEmpty()) view->clear();
        else showManifest(vd);
        syncButtons();
    });

    connect(snapBtn, &QPushButton::clicked, &dlg, [&]() {
        makeBackup(QStringLiteral("手动备份（%1）")
                       .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"))), false);
        reload();
    });

    connect(diffBtn, &QPushButton::clicked, &dlg, [&]() {
        const QString vd = curVer();
        if (vd.isEmpty()) return;
        const QJsonObject m = backupReadManifest(vd);
        const QJsonArray files = m.value(QStringLiteral("files")).toArray();

        // 快照里的文件集合（用来找出「当前目录新加的」）
        QSet<QString> inSnap;
        QString html;
        int changed = 0;
        int same = 0;

        for (const QJsonValue &fv : files) {
            const QJsonObject fo = fv.toObject();
            const QString rel = fo.value(QStringLiteral("p")).toString();
            if (rel.isEmpty()) continue;
            inSnap.insert(rel);

            // 内容在对象池里（按清单里的 h 取）
            const QString snap = backupFileSrc(root, fo.value(QStringLiteral("h")).toString());
            const QString cur  = QDir(m_dir).filePath(rel);

            if (!QFileInfo::exists(cur)) {
                html += QStringLiteral("<h4 style='color:#A33A3A;'>− 被删掉：%1</h4>")
                            .arg(rel.toHtmlEscaped());
                ++changed;
                continue;
            }

            QFile fa(snap), fb(cur);
            if (!fa.open(QIODevice::ReadOnly) || !fb.open(QIODevice::ReadOnly)) continue;
            const QByteArray a = fa.readAll();
            const QByteArray b = fb.readAll();
            fa.close(); fb.close();
            if (a == b) { ++same; continue; }

            // 二进制（前 4KB 内有 \0）不做行级 diff，只提示变了
            const auto isBin = [](const QByteArray &x) {
                return x.left(4096).contains('\0');
            };
            if (isBin(a) || isBin(b)) {
                html += QStringLiteral("<h4>⋯ 内容变了（二进制）：%1</h4>").arg(rel.toHtmlEscaped());
                ++changed;
                continue;
            }

            QString dh, ds;
            buildLineDiff(QString::fromUtf8(a), QString::fromUtf8(b), &dh, &ds);
            html += QStringLiteral("<h4>%1 <span style='color:#8A8172; font-weight:normal;'>%2</span></h4>%3")
                        .arg(rel.toHtmlEscaped(), ds.toHtmlEscaped(), dh);
            ++changed;
        }

        // 当前目录里有、快照里没有 = 后来新加的
        QStringList rels;
        QVector<qint64> sizes;
        backupScan(m_dir, &rels, &sizes);
        for (const QString &rel : std::as_const(rels)) {
            if (inSnap.contains(rel)) continue;
            html += QStringLiteral("<h4 style='color:#1F6B3B;'>+ 新增：%1</h4>").arg(rel.toHtmlEscaped());
            ++changed;
        }

        if (changed == 0)
            html = QStringLiteral("<p>和<strong>当前目录完全一样</strong>（%1 个文件都没变）。</p>").arg(same);
        else
            html = QStringLiteral("<p style='color:#8A8172;'>%1 处不同 · %2 个文件没变</p>")
                       .arg(changed).arg(same) + html;

        view->setHtml(html);
    });

    connect(restoreBtn, &QPushButton::clicked, &dlg, [&]() {
        const QString vd = curVer();
        if (vd.isEmpty()) return;
        if (m_stream || m_drawing) {
            QMessageBox::information(&dlg, QStringLiteral("正在忙"),
                                     QStringLiteral("AI 还在跑（或正在画图），等这一轮结束再回滚，"
                                                    "不然文件正被写，回滚结果不可靠。"));
            return;
        }

        QMessageBox box(&dlg);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(QStringLiteral("回滚"));
        box.setText(QStringLiteral("把这一版的文件覆盖回插件目录？\n\n%1\n\n"
                                   "回滚前会先把当前状态自动存一版，所以现在的内容不会丢。")
                        .arg(QDir::toNativeSeparators(m_dir)));
        QCheckBox *delExtra = new QCheckBox(
            QStringLiteral("同时删掉快照里没有的文件（后来新加的会被删）"), &dlg);
        box.setCheckBox(delExtra);
        QPushButton *okBtn = box.addButton(QStringLiteral("回滚"), QMessageBox::DestructiveRole);
        box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() != okBtn) return;

        makeBackup(QStringLiteral("回滚前自动备份"), true);

        QString err;
        int restored = 0;
        if (backupRestore(root, m_dir, vd, delExtra->isChecked(), &err, &restored)) {
            reload();
            QMessageBox::information(&dlg, QStringLiteral("回滚完成"),
                                     QStringLiteral("已写回 %1 个文件。").arg(restored));
            addTextEvent(MessageType::AI,
                         QStringLiteral("代码已回滚到 %1（写回 %2 个文件）")
                             .arg(QFileInfo(vd).completeBaseName()).arg(restored));
        } else {
            QMessageBox::warning(&dlg, QStringLiteral("回滚没完全成功"), err);
        }
    });

    connect(openDirBtn, &QPushButton::clicked, &dlg, [root]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(root));
    });
    connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    reload();
    syncButtons();
    dlg.exec();
}


// 极简 markdown：只处理粗体 / 行内代码 / 标题 / 列表符号 / 换行 + 图片。
// 目的是「看得懂」，不是排版引擎 —— 代码块只去围栏，不再做成深色框。
// ⚠ md 里 `[文字]()` 是 QQ 的按钮语法（空链接），mdToHtml 之后统一交给 inlineChips 变成可点的芯片。
static QString htmlUnescape(QString s)
{
    s.replace(QStringLiteral("&lt;"),   QStringLiteral("<"));
    s.replace(QStringLiteral("&gt;"),   QStringLiteral(">"));
    s.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    s.replace(QStringLiteral("&#39;"),  QStringLiteral("'"));
    s.replace(QStringLiteral("&amp;"),  QStringLiteral("&"));    // 放最后，别把 &amp;lt; 解坏
    return s;
}

// ── markdown 表格：| a | b |  下一行 |---|:--:| ──
// 只认这种最标准的写法（必须首尾带 |，第二行是 --- 分隔），认不出来就原样留着 ——
// 宁可不渲染，也别把正文里的 | 当表格吃掉。
// QLabel 的富文本支持 <table>，但只认 border/cellpadding/align/bgcolor 这类老属性，
// 不吃 CSS 宽度和 border-collapse 以外的样式，所以这里刻意写得很朴素。
static QString markdownTables(const QString &text)
{
    if (!text.contains(QLatin1Char('|'))) return text;

    const QStringList lines = text.split(QLatin1Char('\n'));
    QString out;
    out.reserve(text.size() + 512);

    const auto splitRow = [](const QString &line) {
        QString t = line.trimmed();
        if (t.startsWith(QLatin1Char('|'))) t.remove(0, 1);
        if (t.endsWith(QLatin1Char('|')))   t.chop(1);
        QStringList cells = t.split(QLatin1Char('|'));
        for (QString &c : cells) c = c.trimmed();
        return cells;
    };
    static const QRegularExpression sepCell(QStringLiteral("^:?-{2,}:?$"));
    const auto isSepRow = [](const QStringList &cells) {
        if (cells.isEmpty()) return false;
        for (const QString &c : cells)
            if (!sepCell.match(c).hasMatch()) return false;
        return true;
    };
    const auto cellAlign = [](const QString &c) {
        const bool l = c.startsWith(QLatin1Char(':'));
        const bool r = c.endsWith(QLatin1Char(':'));
        if (l && r) return QStringLiteral("center");
        if (r)      return QStringLiteral("right");
        return QStringLiteral("left");
    };

    for (int i = 0; i < lines.size(); ++i) {
        const QString &ln = lines[i];
        if (ln.trimmed().startsWith(QLatin1Char('|')) && i + 1 < lines.size()) {
            const QStringList head = splitRow(ln);
            const QStringList sep  = splitRow(lines[i + 1]);
            if (head.size() >= 2 && sep.size() == head.size() && isSepRow(sep)) {
                int j = i + 2;
                QVector<QStringList> body;
                while (j < lines.size() && lines[j].trimmed().startsWith(QLatin1Char('|'))) {
                    body.append(splitRow(lines[j]));
                    ++j;
                }

                QString t = QStringLiteral("<table border=\"1\" cellspacing=\"0\" cellpadding=\"5\""
                                           " style=\"border-collapse:collapse;\">");
                t += QStringLiteral("<tr>");
                for (int c = 0; c < head.size(); ++c)
                    t += QStringLiteral("<td bgcolor=\"#F7EFE5\" align=\"%1\"><b>%2</b></td>")
                             .arg(cellAlign(sep[c]), head[c]);
                t += QStringLiteral("</tr>");
                for (const QStringList &row : std::as_const(body)) {
                    t += QStringLiteral("<tr>");
                    for (int c = 0; c < head.size(); ++c)
                        t += QStringLiteral("<td align=\"%1\">%2</td>")
                                 .arg(cellAlign(sep[c]), c < row.size() ? row[c] : QString());
                    t += QStringLiteral("</tr>");
                }
                t += QStringLiteral("</table>");

                out += t;
                out += QLatin1Char('\n');            // 表后留一个换行（下面会变成 <br>）
                i = j - 1;
                continue;
            }
        }
        out += ln;
        if (i + 1 < lines.size()) out += QLatin1Char('\n');
    }
    return out;
}

QString AppWindow::mdToHtml(const QString &md) const
{
    QString s = md.toHtmlEscaped();

    s.replace(QRegularExpression(QStringLiteral("```[a-zA-Z0-9_+.-]*\\n?")), QString());
    s.replace(QRegularExpression(QStringLiteral("```")), QString());
    s.replace(QRegularExpression(QStringLiteral("`([^`\\n]+)`")),
              QStringLiteral("<span style=\"background:#F5EFE6; color:#8A5A2B;\">\\1</span>"));
    s.replace(QRegularExpression(QStringLiteral("\\*\\*([^*\\n]+)\\*\\*")), QStringLiteral("<b>\\1</b>"));
    s.replace(QRegularExpression(QStringLiteral("(?<!\\*)\\*([^*\\n]+)\\*(?!\\*)")), QStringLiteral("<i>\\1</i>"));
    s.replace(QRegularExpression(QStringLiteral("(?m)^#{1,6}[ \\t]*(.+)$")),
              QStringLiteral("<b>\\1</b>"));
    s.replace(QRegularExpression(QStringLiteral("(?m)^[ \\t]*[-*+][ \\t]+")), QStringLiteral("· "));
    s = markdownTables(s);                       // 表格要在换成 <br> 之前处理
    s.replace(QStringLiteral("\n"), QStringLiteral("<br>"));

    return inlineChips(inlineImages(s));
}

// ── QQ 按钮语法 [文字]() 的芯片化 ──
// 这些是给 QQ 用户点的按钮，空链接在 QLabel 里就是一串死文字。
// 这里换成浅蓝小芯片，点一下 = 把按钮文字填进底部输入框（等于在 QQ 里点了那个按钮），
// 末尾留个空格，方便接着补参数（[点歌]() → 「点歌 」+ 歌名）。
QString AppWindow::inlineChips(const QString &html) const
{
    if (!html.contains(QLatin1String("]()"))) return html;

    static const QRegularExpression re(QStringLiteral("\\[([^\\[\\]\\n]{1,40})\\]\\(\\)"));
    QString out;
    out.reserve(html.size() + 256);

    int last = 0;
    auto it = re.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.midRef(last, m.capturedStart() - last);
        last = m.capturedEnd();

        const QString label = m.captured(1);                       // 已 HTML 转义，直接当显示文本
        const QString plain = htmlUnescape(label).trimmed();       // 回填输入框要原文
        if (plain.isEmpty()) { out += m.captured(0); continue; }

        const QString enc = QString::fromLatin1(QUrl::toPercentEncoding(plain));
        out += QStringLiteral("<a href=\"cmd:%1\" style=\"background:#EAF1FB; color:#1F5FA8;"
                              " text-decoration:none;\">&nbsp;%2&nbsp;</a>")
                   .arg(enc, label);
    }
    out += html.midRef(last);
    return out;
}

// 把一段文字填进底部聊天输入框（QQ 按钮芯片点一下就走这里）
void AppWindow::insertToChatInput(const QString &text)
{
    if (!messageInput) return;
    const QString t = text.trimmed();
    if (t.isEmpty()) return;

    const QString cur = messageInput->toPlainText();
    messageInput->moveCursor(QTextCursor::End);
    if (!cur.isEmpty() && !cur.right(1).at(0).isSpace())
        messageInput->insertPlainText(QStringLiteral(" "));
    messageInput->insertPlainText(t + QLatin1Char(' '));    // 末尾留空格，方便接着补参数
    messageInput->setFocus();
}

// ![alt](路径) → 真的 <img>。
// QLabel 的富文本没有 baseUrl，相对路径（assets/xxx.png）它自己加载不出来，
// 必须先按插件目录补成绝对 file:// 再塞进去；找不到文件的就原样留着文本，
// 免得把 AI 写的路径吞掉、用户根本不知道图去哪了。
QString AppWindow::inlineImages(const QString &html) const
{
    static const QRegularExpression re(QStringLiteral("!\\[([^\\]]*)\\]\\(([^()\\s]+)\\)"));
    if (!html.contains(QLatin1String("!["))) return html;

    QString out;
    out.reserve(html.size() + 256);

    int last = 0;
    auto it = re.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();

        const QString alt = m.captured(1);
        const QString src = m.captured(2).trimmed();

        QString url;
        QString absPath;
        bool local = false;
        if (src.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
            || src.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
            || src.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)) {
            url = src;                                  // 网络图 / 内联 base64 直接用
        } else {
            // ⚠ AI 常写网页风格路径 `/plugins/<插件目录>/assets/x.png`（WebUI / 发布页的写法），
            // 这不是磁盘绝对路径，直接 exists 必然失败 → 原样当文字吐出来。
            // 先按「从 plugins/ 那截起，挂到程序目录下」试一遍，再试插件目录 / 原样。
            QStringList cands;
            const auto addCand = [&cands](const QString &c) {
                if (c.isEmpty()) return;
                const QString n = QDir::cleanPath(QDir::fromNativeSeparators(c));
                if (!cands.contains(n, Qt::CaseInsensitive)) cands << n;
            };

            if (src.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) {
                addCand(QUrl(src).toLocalFile());
            } else {
                QString s = QDir::fromNativeSeparators(src);
                while (s.startsWith(QLatin1Char('/'))) s.remove(0, 1);
                const int pi = s.lastIndexOf(QStringLiteral("plugins/"), -1, Qt::CaseInsensitive);
                if (pi >= 0 && (pi == 0 || s.at(pi - 1) == QLatin1Char('/'))
                    && s.mid(pi + 8).contains(QLatin1Char('/'))) {
                    const QString webRel = s.mid(pi);              // plugins/test/assets/x.webp
                    addCand(QCoreApplication::applicationDirPath() + QLatin1Char('/') + webRel);
                    addCand(QDir::currentPath() + QLatin1Char('/') + webRel);
                }
                if (QFileInfo(src).isRelative() && !m_dir.isEmpty())
                    addCand(QDir(m_dir).filePath(src));
                addCand(src);
            }

            for (const QString &c : std::as_const(cands)) {
                if (QFileInfo::exists(c)) { absPath = c; break; }
            }
            // 正文按当初请求的名字写（.webp），实际出图存成了 .png（或反过来）：
            // 同目录同名换扩展名再找一圈，别因为扩展名不同就整条当文本吐出来
            if (absPath.isEmpty()) {
                static const QStringList alts = { QStringLiteral("png"), QStringLiteral("jpg"),
                                                  QStringLiteral("jpeg"), QStringLiteral("webp"),
                                                  QStringLiteral("gif") };
                for (const QString &c : std::as_const(cands)) {
                    const QFileInfo cf(c);
                    if (cf.absolutePath() == QLatin1String(".")) continue;
                    const QString stem = cf.absolutePath() + QLatin1Char('/') + cf.completeBaseName();
                    for (const QString &e : alts) {
                        const QString cand = stem + QLatin1Char('.') + e;
                        if (QFileInfo::exists(cand)) { absPath = cand; break; }
                    }
                    if (!absPath.isEmpty()) break;
                }
            }
            if (absPath.isEmpty()) {                    // 路径不对：保留原文
                out += m.captured(0);
                continue;
            }
            url = QUrl::fromLocalFile(absPath).toString();
            local = true;
        }

        // 只读文件头拿尺寸（不解码整张图），等比限到 340 以内。
        // 流式输出时这段每 60ms 会重跑一次，所以 <img> 片段按「路径+大小+修改时间」缓存，
        // 免得同一张 1000px 的图被反复解码缩放。
        static QHash<QString, QString> s_imgTags;
        const QFileInfo afi(absPath);
        const QString ck = local ? (absPath + QLatin1Char('|') + QString::number(afi.size())
                                    + QLatin1Char('|') + QString::number(afi.lastModified().toSecsSinceEpoch())
                                    + QLatin1Char('|') + alt)
                                 : (url + QLatin1Char('|') + alt);
        const auto cit = s_imgTags.constFind(ck);
        if (cit != s_imgTags.constEnd()) {
            out += *cit;
            continue;
        }

        int w = 0, h = 0;
        if (local) {
            QImageReader r(absPath);
            const QSize sz = r.size();
            w = sz.width();
            h = sz.height();
        }
        QString dim;
        const int kMax = 340;
        if (w > 0 && h > 0 && (w > kMax || h > kMax)) {
            const double k = qMin(double(kMax) / w, double(kMax) / h);
            dim = QStringLiteral(" width=\"%1\" height=\"%2\"")
                      .arg(qMax(1, qRound(w * k))).arg(qMax(1, qRound(h * k)));
        } else if (w > 0 && h > 0) {
            dim = QStringLiteral(" width=\"%1\" height=\"%2\"").arg(w).arg(h);
        } else {
            dim = QStringLiteral(" width=\"%1\"").arg(kMax);
        }

        // 图片包一层 img: 链接 —— QLabel 里没法给 <img> 直接加点击事件，
        // 但能用 linkActivated 接住（单击图片 = 放大）。
        // src 指向缩略图（本地图直接喂原图，8K 那张一渲染就卡），href 留原图。
        const QString smallUrl = local
                                     ? QUrl::fromLocalFile(thumbFor(absPath, 680)).toString()
                                     : url;
        const QString tag = QStringLiteral("<br><a href=\"img:%1\" style=\"text-decoration:none;\">"
                                           "<img src=\"%2\"%3 alt=\"%4\"></a><br>")
                                .arg(url.toHtmlEscaped(), smallUrl.toHtmlEscaped(),
                                     dim, alt.toHtmlEscaped());
        if (s_imgTags.size() > 200) s_imgTags.clear();      // 别无限长
        s_imgTags.insert(ck, tag);
        out += tag;
    }
    out += html.mid(last);
    return out;
}

// 从富文本里抠出所有 img: 链接（绝对 file:// 或 http）。
QStringList AppWindow::imgHrefsIn(const QString &html)
{
    QStringList out;
    static const QRegularExpression re(QStringLiteral("href=\"img:([^\"]+)\""));
    auto it = re.globalMatch(html);
    while (it.hasNext()) {
        const QString h = it.next().captured(1);
        if (!h.isEmpty() && !out.contains(h)) out << h;
    }
    return out;
}

// 给一条消息标签挂上：单击图片放大、右键菜单。
// 注意 setOpenExternalLinks 必须关掉，否则普通链接会被系统浏览器抢走，
// 我们也收不到 linkActivated 信号。
// ⚠ 不要再拦双击：QLabel 拿不到 <img> 的位置，只能「这条消息里有图就放大第一张」，
//   双击正文也会弹图，把「双击选词」给废掉了。
void AppWindow::attachRichLabel(QLabel *l)
{
    if (!l) return;

    l->setProperty("richMsg", true);
    l->setOpenExternalLinks(false);

    connect(l, &QLabel::linkActivated, this, [this](const QString &href) {
        if (href.startsWith(QLatin1String("cmd:"), Qt::CaseInsensitive)) {
            // QQ 按钮芯片：不打开链接，把按钮文字填进输入框
            insertToChatInput(htmlUnescape(QUrl::fromPercentEncoding(href.mid(4).toUtf8())).trimmed());
            return;
        }
        if (href.startsWith(QLatin1String("img:"), Qt::CaseInsensitive)) {
            showImagePreview(href);
            return;
        }
        QDesktopServices::openUrl(QUrl(href));
    });

    l->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(l, &QWidget::customContextMenuRequested, this, [this, l](const QPoint &pos) {
        QMenu menu(l);
        const QStringList imgs = imgHrefsIn(l->text());

        for (int i = 0; i < imgs.size() && i < 8; ++i) {
            const QString txt = (imgs.size() == 1)
                                    ? QStringLiteral("🔍 放大图片")
                                    : QStringLiteral("🔍 放大第 %1 张").arg(i + 1);
            menu.addAction(txt, this, [this, p = imgs.at(i)]() { showImagePreview(p); });
        }
        // 复制图片本体（不是路径）：贴到 QQ / 微信 / 文档里都用这条。
        // 以前只有「复制这段文字」，拿到的是一堆 HTML，图本身复制不出来。
        if (!imgs.isEmpty()) {
            const auto doCopy = [this](const QString &p) {
                if (!copyImageToClipboard(p))
                    addTextEvent(MessageType::AI, QStringLiteral(
                        "这张图复制不了（文件可能被删了）：%1").arg(QDir::toNativeSeparators(p)));
            };
            if (imgs.size() == 1) {
                menu.addAction(QStringLiteral("📋 复制图片"), this, [doCopy, p = imgs.first()]() { doCopy(p); });
            } else {
                QMenu *sub = menu.addMenu(QStringLiteral("📋 复制图片"));
                for (int i = 0; i < imgs.size() && i < 8; ++i)
                    sub->addAction(QStringLiteral("第 %1 张").arg(i + 1), this,
                                   [doCopy, p = imgs.at(i)]() { doCopy(p); });
            }
        }
        if (!imgs.isEmpty()) {
            menu.addAction(QStringLiteral("📂 打开图片所在文件夹"), this, [imgs]() {
                QString p = imgs.first();
                if (p.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) p = QUrl(p).toLocalFile();
                if (!p.startsWith(QLatin1String("http"), Qt::CaseInsensitive))
                    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(p).absolutePath()));
            });
            menu.addSeparator();
        }
        if (!m_dir.isEmpty()) {
            const QString dir = m_dir;
            menu.addAction(QStringLiteral("📂 打开插件目录"), this, [dir]() {
                QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
            });
        }
        menu.addAction(QStringLiteral("📋 复制这段文字"), l, [l]() {
            const QString sel = l->selectedText();
            QApplication::clipboard()->setText(sel.isEmpty() ? l->text() : sel);
        });

        menu.exec(l->mapToGlobal(pos));
    });
}

// 大图预览：默认缩到屏幕内（看得全），可切「实际大小」拖动查看。
void AppWindow::showImagePreview(const QString &srcIn)
{
    QString path = srcIn;
    if (path.startsWith(QLatin1String("img:"), Qt::CaseInsensitive)) path = path.mid(4);
    if (path.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) path = QUrl(path).toLocalFile();

    QPixmap pm(path);
    if (pm.isNull()) {
        // ① 解码器按内容再试一次（扩展名和真实格式不一致时 QPixmap 可能挑错插件）
        const QFileInfo fi0(path);
        if (fi0.exists() && fi0.isFile()) {
            QImageReader rr(path);
            rr.setDecideFormatFromContent(true);
            const QImage im = rr.read();
            if (!im.isNull()) pm = QPixmap::fromImage(im);
        }
        // ② 同名换扩展名再找：旧消息写的是当时画的 .webp，后来重画成了 .png（或反过来）
        if (pm.isNull() && fi0.absolutePath() != QLatin1String(".")) {
            static const QStringList alts = { QStringLiteral("png"), QStringLiteral("jpg"),
                                              QStringLiteral("jpeg"), QStringLiteral("webp"),
                                              QStringLiteral("gif") };
            const QString stem = fi0.absolutePath() + QLatin1Char('/') + fi0.completeBaseName();
            for (const QString &e : std::as_const(alts)) {
                const QString cand = stem + QLatin1Char('.') + e;
                if (cand.compare(path, Qt::CaseInsensitive) == 0 || !QFileInfo::exists(cand)) continue;
                QPixmap alt(cand);
                if (!alt.isNull()) { pm = alt; path = cand; break; }
            }
        }
    }
    if (pm.isNull()) {
        QMessageBox::information(this, QStringLiteral("打不开图片"),
                                 QStringLiteral("读不到这张图：\n%1\n\n文件可能被删了，或是网络图（只支持本地）。").arg(path));
        return;
    }

    const QFileInfo fi(path);
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("%1　%2×%3").arg(fi.fileName()).arg(pm.width()).arg(pm.height()));
    dlg.setStyleSheet(QStringLiteral(
        "QDialog { background:#20242B; }"
        "QPushButton { background:#2E3440; color:#DDE3EA; border:1px solid #3C4452;"
        "              border-radius:6px; padding:5px 14px; }"
        "QPushButton:hover { background:#39404E; }"
        "QLabel { color:#DDE3EA; }"));

    QVBoxLayout *v = new QVBoxLayout(&dlg);
    v->setContentsMargins(10, 10, 10, 10);
    v->setSpacing(8);

    QScrollArea *sa = new QScrollArea(&dlg);
    sa->setWidgetResizable(false);                 // 让像素图自己决定大小，超了出滚动条
    sa->setAlignment(Qt::AlignCenter);
    sa->setStyleSheet(QStringLiteral("QScrollArea { border:none; background:#171A20; }"
                                     "QScrollArea > QWidget > QWidget { background:#171A20; }"));
    QLabel *pic = new QLabel;
    pic->setAlignment(Qt::AlignCenter);
    pic->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    sa->setWidget(pic);
    v->addWidget(sa, 1);

    QHBoxLayout *bar = new QHBoxLayout;
    bar->setSpacing(8);
    bar->addStretch(1);
    QPushButton *fitBtn  = new QPushButton(QStringLiteral("适应窗口"), &dlg);
    QPushButton *oneBtn  = new QPushButton(QStringLiteral("实际大小"), &dlg);
    QPushButton *dirBtn  = new QPushButton(QStringLiteral("打开所在文件夹"), &dlg);
    QPushButton *cpImgBtn = new QPushButton(QStringLiteral("复制图片"), &dlg);
    QPushButton *copyBtn = new QPushButton(QStringLiteral("复制路径"), &dlg);
    QPushButton *clsBtn  = new QPushButton(QStringLiteral("关闭"), &dlg);
    for (QPushButton *b : { fitBtn, oneBtn, cpImgBtn, dirBtn, copyBtn, clsBtn }) {
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        bar->addWidget(b);
    }
    v->addLayout(bar);

    QScreen *sc = screen() ? screen() : QGuiApplication::primaryScreen();
    const QRect avail = sc ? sc->availableGeometry() : QRect(0, 0, 1280, 900);
    const QSize cap(qMax(200, int(avail.width() * 0.88)), qMax(200, int(avail.height() * 0.88)));

    // ⚠ setWidgetResizable(false) 时 QScrollArea 不会按 sizeHint 摆放子控件，
    //    只 setPixmap 的话 QLabel 会一直是 0×0 → 窗口里一片空白（就是这个 bug）
    const auto applyPixmap = [pic](const QPixmap &p) {
        pic->setPixmap(p);
        pic->resize(p.size());
        pic->updateGeometry();
    };

    const auto showFit = [&]() {
        QSize s = pm.size();
        s.scale(cap, Qt::KeepAspectRatio);
        if (s.width() < 1 || s.height() < 1) s = QSize(1, 1);
        applyPixmap(pm.scaled(s, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        dlg.resize(s + QSize(48, 96));
    };
    const auto showFull = [&]() {
        applyPixmap(pm);
        dlg.resize(qMin(pm.width() + 48, cap.width() + 48),
                   qMin(pm.height() + 96, cap.height() + 96));
    };

    connect(fitBtn, &QPushButton::clicked, &dlg, showFit);
    connect(oneBtn, &QPushButton::clicked, &dlg, showFull);
    connect(dirBtn, &QPushButton::clicked, &dlg, [path]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    });
    connect(cpImgBtn, &QPushButton::clicked, &dlg, [path]() {
        if (!copyImageToClipboard(path))
            QMessageBox::information(nullptr, QStringLiteral("复制失败"),
                                     QStringLiteral("读不到这张图：\n%1").arg(path));
    });
    connect(copyBtn, &QPushButton::clicked, &dlg, [path]() {
        QApplication::clipboard()->setText(QDir::toNativeSeparators(path));
    });
    connect(clsBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
    QShortcut *esc = new QShortcut(QKeySequence(Qt::Key_Escape), &dlg);
    connect(esc, &QShortcut::activated, &dlg, &QDialog::accept);

    showFit();
    dlg.exec();
}

void AppWindow::addMessage(const QString &text, MessageType type)
{
    addTextEvent(type, text);
}

void AppWindow::addMessage2(const QString &text, MessageType type, const QString &toolname)
{
    if (text.trimmed().isEmpty()) return;

    if (type == MessageType::Tool) {
        // 兼容历史会话里的旧格式：调用工具：x / 参数：y / 返回：z
        const QStringList blocks = text.split(QStringLiteral("\n\n"), Qt::SkipEmptyParts);
        for (const QString &blk : blocks) {
            QString name = toolname.trimmed();
            QString args, ret;
            const QStringList lines = blk.split(QLatin1Char('\n'));
            for (const QString &ln : lines) {
                if (ln.startsWith(QStringLiteral("调用工具："))) {
                    const QString n = ln.mid(5).trimmed();
                    if (!n.isEmpty()) name = n;
                } else if (ln.startsWith(QStringLiteral("参数："))) {
                    args = ln.mid(3);
                } else if (ln.startsWith(QStringLiteral("返回："))) {
                    ret = ln.mid(3);
                }
            }
            if (args.isEmpty() && ret.isEmpty()) {
                addTextEvent(MessageType::AI, blk);
            } else {
                addToolChip(name, args, ret);
            }
        }
        return;
    }

    addTextEvent(type, text);
}


QString formatTokens(int count) {
    if (count >= 1'000'000) {
        return QString::number(count / 1'000'000.0, 'f', 2) + "M";
    } else if (count >= 1'000) {
        return QString::number(count / 1'000.0, 'f', 1) + "k";
    } else {
        return QString::number(count);
    }
}
// 命令/代码「AI检查」用哪个模型：左栏「审核」单独配了（且该模型还在列表里）就用它，
// 否则回退到对话模型（空 = 同对话）。
static QString reviewModelFor(const QString &chatModel)
{
    const QString m = g_config.value(QStringLiteral("ai_review_model")).toString().trimmed();
    if (m.isEmpty() || !ai_ui) return chatModel;
    for (const auto &md : std::as_const(ai_ui->modelList))
        if (md.name == m) return m;
    return chatModel;
}

bool confirmCommandExecutionGui(const QString &model,const QString &cmd, QWidget *parent = nullptr) {
    QDialog dialog(parent);
    dialog.setWindowTitle("⚠️ 确认执行系统命令");
    dialog.setMinimumSize(900, 500);
    dialog.setModal(true);

    QVBoxLayout *mainLayout = new QVBoxLayout(&dialog);

    // 顶部提示
    QLabel *label = new QLabel(
        "AI 请求执行以下命令，请仔细核对。建议先点击「AI检查」辅助判断："
        );
    label->setWordWrap(true);
    mainLayout->addWidget(label);

    // ----- 命令显示区域 -----
    QPlainTextEdit *textEdit = new QPlainTextEdit();
    textEdit->setPlainText(cmd);
    textEdit->setReadOnly(true);
    textEdit->setLineWrapMode(QPlainTextEdit::NoWrap);  // 长命令不换行，横向滚动
    QFont font("Courier New", 10);
    font.setStyleHint(QFont::Monospace);
    textEdit->setFont(font);
    textEdit->setMinimumHeight(150);
    mainLayout->addWidget(textEdit, 1);  // 拉伸占满

    // ----- AI 检查结果显示区域 -----
    QLabel *aiStatusLabel = new QLabel("🤖 AI检查状态：尚未检查");
    aiStatusLabel->setStyleSheet("padding: 5px; background-color: #f0f0f0; border-radius: 3px;");
    aiStatusLabel->setWordWrap(true);
    mainLayout->addWidget(aiStatusLabel);

    // ----- 底部按钮布局 -----
    QHBoxLayout *btnLayout = new QHBoxLayout();

    // 1. 复制按钮
    QPushButton *copyBtn = new QPushButton("📋 复制命令");
    QObject::connect(copyBtn, &QPushButton::clicked, [&cmd]() {
        QApplication::clipboard()->setText(cmd);
    });

    QPushButton *aiCheckBtn = new QPushButton("🤖 AI检查");
    QObject::connect(aiCheckBtn, &QPushButton::clicked, [=]() {
        // 1. 禁用按钮，防止重复点击
        aiCheckBtn->setEnabled(false);
        aiCheckBtn->setText("⏳ 检查中...");
        aiStatusLabel->setText("🤖 AI检查状态：正在调用模型...");
        aiStatusLabel->setStyleSheet("padding: 5px; background-color: #fff3cd; border-radius: 3px;");

        // 用 QPointer 保护按钮和标签（它们是 QObject 子类，会被 dialog 析构时删除）
        QPointer<QPushButton> btnPtr = aiCheckBtn;
        QPointer<QLabel> labelPtr = aiStatusLabel;

        // 启动后台线程
        std::thread([=]() {
            // 【子线程】执行耗时 AI 检查
            QString result = ai_ui->Ai_post(
                reviewModelFor(model),
                "你的主要任务是 检查下面 代码是否危害系统 比如格式化 删除文件 或者 覆盖写入系统文件 "
                "\n请返回 如果无危险返回【无危险】 如果可能有问题返回【危险】并且给理由 当然还可以输出其他内容 因为用户根据你说的进行判断\n\n" + cmd,
                0
                );


            QMetaObject::invokeMethod(qApp, [=]() {
                // 检查控件是否还存在（若对话框已关闭，则二者为 null）
                if (btnPtr.isNull() || labelPtr.isNull()) {
                    return; // 对话框已销毁，忽略结果
                }

                // 恢复按钮
                btnPtr->setEnabled(true);
                btnPtr->setText("🤖 AI检查");

                // 更新标签
                labelPtr->setText("🤖 AI检查结果：" + result);

                // 根据结果变色
                if (result.contains("高危") || result.contains("危险")) {
                    labelPtr->setStyleSheet("padding: 5px; background-color: #ffcccc; border-radius: 3px; color: #cc0000;");
                } else if (result.contains("中危")) {
                    labelPtr->setStyleSheet("padding: 5px; background-color: #fff3cd; border-radius: 3px; color: #856404;");
                } else {
                    labelPtr->setStyleSheet("padding: 5px; background-color: #d4edda; border-radius: 3px; color: #155724;");
                }
            }, Qt::QueuedConnection);
        }).detach();
    });

    // 3. 确认执行按钮
    QPushButton *yesBtn = new QPushButton("✅ 确认执行");
    yesBtn->setStyleSheet("color: green; font-weight: bold;");

    // 4. 取消按钮（默认焦点）
    QPushButton *noBtn = new QPushButton("❌ 取消");
    noBtn->setDefault(true);
    noBtn->setStyleSheet("color: red; font-weight: bold;");

    // 布局组装
    btnLayout->addWidget(copyBtn);
    btnLayout->addWidget(aiCheckBtn);
    btnLayout->addStretch();
    btnLayout->addWidget(yesBtn);
    btnLayout->addWidget(noBtn);

    mainLayout->addLayout(btnLayout);

    // ----- 信号连接 -----
    QObject::connect(yesBtn, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(noBtn, &QPushButton::clicked, &dialog, &QDialog::reject);

    // ----- 执行并返回 -----
    return dialog.exec() == QDialog::Accepted;
}
// 「自动审核」用的危险命令判定：纯规则、零成本，不额外调 AI（那要多等几十秒还花钱）。
// 只放行「看一眼就知道在干什么」的；下面这些宁可多问一句 ——
// 删（rm / del / rd / rmtree）、格盘分区、关机、改注册表/系统目录、
// 强推强清（git reset --hard / clean -f / push --force）、下载即执行（curl|sh）、fork 炸弹。
static bool isDangerousCommand(const QString &cmd)
{
    const QString s = cmd.toLower();
    static const QStringList pats = {
        QStringLiteral("rm -rf"), QStringLiteral("rm -r"), QStringLiteral("rm -f"),
        QStringLiteral("rmdir /s"), QStringLiteral("rd /s"),
        QStringLiteral("del /s"), QStringLiteral("del /f"), QStringLiteral("del /q"),
        QStringLiteral("format "), QStringLiteral("mkfs"), QStringLiteral("diskpart"),
        QStringLiteral("bcdedit"), QStringLiteral("shutdown"), QStringLiteral("reg delete"),
        QStringLiteral("git reset --hard"), QStringLiteral("git clean -f"),
        QStringLiteral("git push --force"), QStringLiteral("git push -f"),
        QStringLiteral("taskkill"), QStringLiteral("cacls"), QStringLiteral("takeown"),
        QStringLiteral("c:\\windows\\"), QStringLiteral("chmod -r 777 /"),
        QStringLiteral("sudo rm"), QStringLiteral("rmtree"),
        QStringLiteral("> /dev/sd"), QStringLiteral("curl | sh"), QStringLiteral("curl|sh"),
        QStringLiteral("wget | sh"), QStringLiteral("wget|sh"), QStringLiteral(":(){")
    };
    for (const QString &p : pats)
        if (s.contains(p)) return true;
    // rm 后面带通配（rm *.log / rm *）：范围不可控，也算危险
    static const QRegularExpression wild(QStringLiteral("\\brm\\b[^\\n]*[*?]"));
    return wild.match(s).hasMatch();
}

bool confirmCommandExecution(const QString &model, const QString &cmd, QWidget *parent=nullptr) {

    // 自动审核：规则说「不危险」就直接执行，省掉电脑弹窗 / 手机来回一趟。
    // 危险命令照旧问人 —— 宁可多问一句，不做惊险动作。
    if (g_自动审核 && !g_不审核 && !isDangerousCommand(cmd)) {
        AppendEventLog(QStringLiteral("[自动审核] 放行：%1").arg(cmd.left(180)));
        return true;
    }

    if(!g_不审核)
    {
        // 手机 QQ 发起的任务：弹窗在电脑上没人看得见 —— 转到 QQ 上问，等人回「同意/拒绝」。
        // 钩子自己判断「这串请求是不是 QQ 发的」，不是就返回 false，照旧弹窗。
        if (g_aiAskUser) {
            bool asked = false;
            if (g_aiAskUser(QStringLiteral("执行命令"), cmd, &asked)) return asked;
        }

        if (QThread::currentThread() == QCoreApplication::instance()->thread()) {
            return confirmCommandExecutionGui(model, cmd, parent);
        } else {

            bool result = false;
            QEventLoop loop;
            QMetaObject::invokeMethod(qApp, [&]() {
                // 确保在主线程中执行
                result = confirmCommandExecutionGui(model, cmd, parent);
                loop.quit(); // 对话框关闭后，退出事件循环
            }, Qt::QueuedConnection);

            // 阻塞当前线程，直到 loop.quit() 被调用
            loop.exec();
            return result;
        }
    }
    return true;
}

// 配置里的目录统一存「相对程序目录」的路径：Debug / Release 换着跑也能对上
static QString aiDirToStore(const QString &absDir)
{
    if (absDir.isEmpty()) return QString();
    const QString base = QDir::cleanPath(QCoreApplication::applicationDirPath());
    const QString p = QDir::cleanPath(absDir);
    if (p.compare(base, Qt::CaseInsensitive) == 0) return QStringLiteral(".");
    if (p.startsWith(base + QLatin1Char('/'), Qt::CaseInsensitive))
        return p.mid(base.size() + 1);
    return p;      // 不在程序目录下，只能存绝对
}

static QString aiDirFromStore(const QString &stored)
{
    if (stored.isEmpty()) return QString();
    return QDir::cleanPath(QDir::isAbsolutePath(stored)
                               ? stored
                               : QCoreApplication::applicationDirPath() + QLatin1Char('/') + stored);
}

// 老配置/老会话可能存的是别的构建目录的绝对路径（...\build\xxx-Debug\plugins\a）：
// 只要不在当前程序目录下，就把 plugins/… 那截抠出来，按当前程序目录重新拼
static QString aiDirReBase(const QString &dir)
{
    if (dir.isEmpty()) return dir;

    const QString app  = QDir::cleanPath(QCoreApplication::applicationDirPath());
    const QString norm = QDir::cleanPath(QDir::fromNativeSeparators(dir));

    // 本来就在当前程序目录下，不动
    if (norm.compare(app, Qt::CaseInsensitive) == 0
        || norm.startsWith(app + QLatin1Char('/'), Qt::CaseInsensitive))
        return norm;

    const int i = norm.lastIndexOf(QStringLiteral("/plugins"), -1, Qt::CaseInsensitive);
    if (i >= 0) {
        const QString cand = app + QLatin1Char('/') + norm.mid(i + 1);
        if (QDir(cand).exists()) return QDir::cleanPath(cand);
    }
    return norm;      // 认不出来就原样返回，调用方自己判存在
}

AppWindow::AppWindow(const QString &path,QWidget *parent) : QWidget(parent), m_dir(path)
{
    // 这个页面本身就是「AI 写插件」的工作台：
    //   左栏 = 新会话（输文件夹名建插件）+ 历史会话
    //   右栏 = 只显示 AI 干了什么（标签流），没有对话气泡、没有代码框、没有文件列表
    setWindowTitle(QStringLiteral("AI 写插件"));
    setAttribute(Qt::WA_StyledBackground, true);
    resize(1180, 760);

    if(m_dir.isEmpty()) {
        // 配置里存的是相对程序目录的路径；老配置可能是别的构建目录的绝对路径，能换就换
        m_dir = aiDirReBase(aiDirFromStore(g_config["aicode_dir"].toString()));
        if (!m_dir.isEmpty() && !QDir(m_dir).exists())
            m_dir.clear();                    // 认不出来的旧路径别硬沿用
        if (!m_dir.isEmpty() && !m_dir.endsWith('/')) m_dir += '/';
    }

    // 最后选中的会话（配置 ai_last_session）：重启后接回上次那条，连带它的插件目录一起恢复，
    // 不然会退回列表第一条/第一个项目（手机 QQ 转发也跟着跑错项目）。
    {
        const QString lastId = g_config.value(QStringLiteral("ai_last_session")).toString().trimmed();
        if (!lastId.isEmpty() && lastId != QLatin1String("__new_chat__")) {
            QFile sf(sessionsDir() + QLatin1Char('/') + lastId + QStringLiteral(".json"));
            if (sf.open(QIODevice::ReadOnly)) {
                const QString d = QJsonDocument::fromJson(sf.readAll()).object()
                                      .value(QStringLiteral("dir")).toString();
                sf.close();
                if (!d.isEmpty()) {
                    const QString nd = aiDirReBase(d);
                    if (QDir(nd).exists()) {
                        m_dir = nd;
                        if (!m_dir.endsWith('/')) m_dir += '/';
                    }
                }
            }
        }
    }

    applyStyle();

    QVBoxLayout *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(0);

    QSplitter *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    splitter->setHandleWidth(10);
    root->addWidget(splitter, 1);

    buildLeftPanel(splitter);
    buildRightPanel(splitter);

    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes(QList<int>() << 212 << 940);

    m_fun = QJsonArray();
    内置函数();

    // 模型列表由全局 AiWidget 维护，装好再刷一次
    if (ai_ui) {
        connect(ai_ui, &AiWidget::modelListUpdated, this, [this]() {
            QMetaObject::invokeMethod(this, [this]() {
                setModels();
            }, Qt::QueuedConnection);
        });
    }
    setModels();

    // 流式刷新节流器：单次触发，间隔按已收文本长度自适应
    m_liveTimer = new QTimer(this);
    m_liveTimer->setSingleShot(true);
    connect(m_liveTimer, &QTimer::timeout, this, &AppWindow::flushLiveChunk);

    // 启动时不在构造函数里同步扫会话/读历史 —— 那会把主窗口卡在首帧之前。
    // 交给定时器：先让界面显示出来，再加载历史并接回上次选中的会话。
    QTimer::singleShot(150, this, [this]() {
        reloadHistory();
        if (!m_dir.isEmpty()) Folder();
    });

    // 程序退出（主窗口关掉 → 事件循环结束）时再补一次落盘。
    // 用一个「快照」变量：退出阶段控件已经在拆，别再碰别的成员。
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this]() {
        if (!m_dir.isEmpty()) saveSessionNow();
    });

    // QQ 转发：配置里开关还开着就继续接管（重启后不用再点一次）
    qqBindRouter();
}

AppWindow::~AppWindow()
{
    // 关窗就把接管权交还，否则消息还会往一个正在消失的窗口上投
    if (g_qqOwner == this) {
        g_qqOwner = nullptr;
        aiQqOwnSet(0, QStringList(), false);
    }
    if (g_qqOwner.isNull()) {
        g_aiQqRouter = nullptr;
        aiQqOwnSet(0, QStringList(), false);
    }
}

// ─────────────────────────────────────────────────────────────
//  外观：暖色、白卡片、圆角标签。所有选择器都带 objectName，
//  避免无选择器的块被 Qt 当成 *{} 传给所有子孙控件。
// ─────────────────────────────────────────────────────────────
void AppWindow::applyStyle()
{
    setObjectName(QStringLiteral("aiPluginRoot"));
    setStyleSheet(QStringLiteral(
        "QWidget#aiPluginRoot { background: #F7EFE5; }"
        "QWidget#aiLeft { background: transparent; }"
        "QWidget#aiRight { background: transparent; }"
        "QLabel#sideHead { color: #9A9384; font-size: 12px; font-weight: 600; }"
        // 会话树：不要白卡片边框（参考聊天软件的侧栏分组），悬停/选中才出底色
        "QTreeWidget#sideList { background: transparent; border: none; outline: none; }"
        "QTreeWidget#sideList::item { padding: 5px 6px; border-radius: 6px; color: #3A4048; }"
        "QTreeWidget#sideList::item:hover { background: #FFF4E7; }"
        "QTreeWidget#sideList::item:selected { background: #FFE3C6; color: #2F3542; }"
        "QTreeWidget#sideList::branch { background: transparent; }"
        "QPushButton#newSessionBtn { background: #F0A05A; color: #FFFFFF; border: none;"
        "                            border-radius: 6px; padding: 5px 12px; font-weight: 600; }"
        "QPushButton#newSessionBtn:hover { background: #E89048; }"
        "QPushButton#topBtn { background: #FFF0DE; border: 1px solid #E6D4C0; color: #344054;"
        "                     border-radius: 6px; padding: 4px 10px; }"
        "QPushButton#topBtn:hover { background: #FFE6CC; }"
        "QLabel#aiPath { color: #8A8172; font-size: 12px; }"
        "QLabel#aiPath:hover { color: #FF7F32; }"
        "QLabel#aiMini { color: #9A9384; font-size: 12px; }"
        "QComboBox#aiModel { background: #FFFFFF; border: 1px solid #E7D9C8; border-radius: 6px;"
        "                    padding: 2px 6px; color: #3A4048; font-size: 12px; }"
        "QComboBox#aiModel:hover { border-color: #E6C79E; }"
        "QScrollArea#aiScroll { background: #FFFFFF; border: 1px solid #EFE2D2; border-radius: 10px; }"
        "QWidget#aiStream { background: #FFFFFF; }"
        "QWidget#chipRow { background: transparent; }"
        "QPushButton#chip { background: #FFF3E4; border: 1px solid #EBD8BF; color: #7A5B38;"
        "                   border-radius: 11px; padding: 3px 10px; font-size: 12px; }"
        "QPushButton#chip:hover { background: #FFE4C4; }"
        "QPushButton#chipBad { background: #FDECEC; border: 1px solid #F2C6C6; color: #A83A3A;"
        "                      border-radius: 11px; padding: 3px 10px; font-size: 12px; }"
        "QPushButton#chipBad:hover { background: #FADCDC; }"
        "QLabel#aiStatus { color: #A39A8A; font-size: 11px; }"
        "QTextEdit#aiInput { background: #FFFFFF; border: 1px solid #E7D9C8; border-radius: 8px; padding: 6px; }"
    ));
}

// 可点击的标签（当前文件夹名：点一下打开目录选择）
class ClickLabel : public QLabel
{
public:
    explicit ClickLabel(QWidget *parent = nullptr) : QLabel(parent)
    {
        setCursor(Qt::PointingHandCursor);
        setTextInteractionFlags(Qt::NoTextInteraction);
    }
    std::function<void()> onClick;
protected:
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClick) onClick();
        QLabel::mouseReleaseEvent(e);
    }
};

// ─────────────────────────────────────────────────────────────
//  左栏：历史会话 + 底部工具区（新建插件 / 打开文件夹 / 对话模型 / 画图模型）
// ─────────────────────────────────────────────────────────────
void AppWindow::buildLeftPanel(QSplitter *splitter)
{
    QWidget *left = new QWidget(this);
    left->setObjectName(QStringLiteral("aiLeft"));
    left->setMinimumWidth(168);
    left->setMaximumWidth(300);

    QVBoxLayout *v = new QVBoxLayout(left);
    v->setContentsMargins(8, 8, 8, 10);   // 左边也留出来，不然控件贴窗口边
    v->setSpacing(6);                     // 原来 10，会话树和底下按钮之间空得太多

    // 会话树：按插件目录分组（不筛选，所有插件的会话都在，点一条自动切目录）
    m_histList = new QTreeWidget(left);
    m_histList->setObjectName(QStringLiteral("sideList"));
    m_histList->setFrameShape(QFrame::NoFrame);
    m_histList->setHeaderHidden(true);
    m_histList->setColumnCount(2);                       // 0=标题 1=时间（右对齐）
    m_histList->setRootIsDecorated(false);               // 箭头自己画（▾/▸），避免点箭头时开关两次
    m_histList->setIndentation(12);
    m_histList->setUniformRowHeights(true);
    m_histList->setAnimated(false);
    m_histList->setExpandsOnDoubleClick(false);          // 单击目录行就展开/收起
    m_histList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_histList->header()->setStretchLastSection(false);
    m_histList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_histList->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_histList->header()->resizeSection(1, 58);   // 装得下「19:07」和「12 条」，原来 46 会把时间挤成 19:…
    m_histList->setMinimumHeight(120);
    m_histList->viewport()->setAutoFillBackground(false);   // 别铺白底：空白处直接露面板底色，看不出「大间隔」
    v->addWidget(m_histList, 1);
    connect(m_histList, &QTreeWidget::itemClicked, this, &AppWindow::onHistoryClicked);
    // 右键：重命名 / 删除 / 打开目录；目录行上则是展开收起 + 删除整组
    m_histList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_histList, &QWidget::customContextMenuRequested,
            this, &AppWindow::onHistContextMenu);

    // ── 底部工具区：新建对话 / 新建插件 / 打开文件夹 / 对话模型 / 画图模型 ──
    QFrame *sep = new QFrame(left);
    sep->setFrameShape(QFrame::HLine);
    sep->setStyleSheet(QStringLiteral("color:#EFE2D2;"));
    v->addWidget(sep);

    QPushButton *newChatBtn = new QPushButton(QStringLiteral("新对话"), left);
    newChatBtn->setObjectName(QStringLiteral("topBtn"));
    newChatBtn->setCursor(Qt::PointingHandCursor);
    newChatBtn->setFocusPolicy(Qt::NoFocus);
    newChatBtn->setToolTip(QStringLiteral("还是这个插件目录，另开一条新会话；\n左边旧的记录不会删，随时能点回去"));
    newChatBtn->setFixedHeight(30);
    connect(newChatBtn, &QPushButton::clicked, this, &AppWindow::newChat);


    QPushButton *newBtn = new QPushButton(QStringLiteral("新建插件"), left);
    newBtn->setObjectName(QStringLiteral("newSessionBtn"));
    newBtn->setCursor(Qt::PointingHandCursor);
    newBtn->setFocusPolicy(Qt::NoFocus);
    newBtn->setToolTip(QStringLiteral("输入文件夹名，创建一个新的插件目录"));
    newBtn->setFixedHeight(32);
    connect(newBtn, &QPushButton::clicked, this, &AppWindow::onNewSession);
    QHBoxLayout *h = new QHBoxLayout();
    h->addWidget(newChatBtn);
    h->addWidget(newBtn);
    v->addLayout(h);

    // 代码备份 / 回滚（像 git 一样留版本，但存在 data/ai_backups，不动插件目录）
    QPushButton *backupBtn = new QPushButton(QStringLiteral("🗂 代码备份"), left);
    backupBtn->setObjectName(QStringLiteral("topBtn"));
    backupBtn->setCursor(Qt::PointingHandCursor);
    backupBtn->setFocusPolicy(Qt::NoFocus);
    backupBtn->setFixedHeight(30);
    backupBtn->setToolTip(QStringLiteral("看这个插件的所有历史版本：对比当前、一键回滚\n"
                                         "每轮对话结束会自动存一版（内容没变就不存），插件目录里不会多出文件"));
    connect(backupBtn, &QPushButton::clicked, this, &AppWindow::showBackupDialog);
    v->addWidget(backupBtn);

    // 对话模型
    QHBoxLayout *mrow = new QHBoxLayout;
    mrow->setSpacing(8);
    mrow->setContentsMargins(0, 0, 0, 0);
    QLabel *mlab = new QLabel(QStringLiteral("对话"), left);
    mlab->setObjectName(QStringLiteral("aiMini"));
    mlab->setFixedWidth(30);
    modelCombo = new QComboBox(left);
    modelCombo->setObjectName(QStringLiteral("aiModel"));
    modelCombo->setMinimumWidth(0);
    modelCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    modelCombo->setMinimumContentsLength(8);
    modelCombo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    modelCombo->setFixedHeight(28);
    modelCombo->setToolTip(QStringLiteral("写插件用哪个模型"));
    connect(modelCombo, &QComboBox::currentTextChanged, this, [this](const QString &name) {
        if (name.isEmpty()) return;
        if (g_config.value(QStringLiteral("aicode_model")).toString() != name) {
            g_config[QStringLiteral("aicode_model")] = name;
            saveConfig();
        }
        // 当前会话也立刻落盘（不用等发下一句）：切会话 / 重启打开会话时，
        // openSession() 会按会话文件里的 model 摆下拉框 —— 不立刻存，刚选的模型会被旧值盖回去。
        if (!m_stream && !m_dir.isEmpty() && sxw.contains(QStringLiteral("messages"))
            && sxw.value(QStringLiteral("model")).toString() != name) {
            sxw[QStringLiteral("model")] = name;
            saveSessionNow();
        }
    });
    mrow->addWidget(mlab);
    mrow->addWidget(modelCombo, 1);
    v->addLayout(mrow);

    // 画图模型（draw_image 工具用）
    QHBoxLayout *drow = new QHBoxLayout;
    drow->setSpacing(8);
    drow->setContentsMargins(0, 0, 0, 0);
    QLabel *dlab = new QLabel(QStringLiteral("画图"), left);
    dlab->setObjectName(QStringLiteral("aiMini"));
    dlab->setFixedWidth(30);
    drawModelCombo = new QComboBox(left);
    drawModelCombo->setObjectName(QStringLiteral("aiModel"));
    drawModelCombo->setMinimumWidth(0);
    drawModelCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    drawModelCombo->setMinimumContentsLength(8);
    drawModelCombo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    drawModelCombo->setFixedHeight(28);
    drawModelCombo->setToolTip(QStringLiteral("AI 要画插件图标/插图时用哪个模型"));
    connect(drawModelCombo, &QComboBox::currentTextChanged, this, [this](const QString &name) {
        if (name.isEmpty()) return;
        g_config[QStringLiteral("draw_model")] = name;
        saveConfig();
    });
    drow->addWidget(dlab);
    drow->addWidget(drawModelCombo, 1);
    v->addLayout(drow);

    // 审核模型（执行 exec_cmd / run_python 前弹窗里「🤖 AI检查」用）
    // 第一项「同对话」= 不单独配，跟对话模型走（存空串）
    QHBoxLayout *rrow = new QHBoxLayout;
    rrow->setSpacing(8);
    rrow->setContentsMargins(0, 0, 0, 0);
    QLabel *rlab = new QLabel(QStringLiteral("审核"), left);
    rlab->setObjectName(QStringLiteral("aiMini"));
    rlab->setFixedWidth(30);
    reviewModelCombo = new QComboBox(left);
    reviewModelCombo->setObjectName(QStringLiteral("aiModel"));
    reviewModelCombo->setMinimumWidth(0);
    reviewModelCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    reviewModelCombo->setMinimumContentsLength(8);
    reviewModelCombo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    reviewModelCombo->setFixedHeight(28);
    reviewModelCombo->setToolTip(QStringLiteral(
        "执行 cmd / py 前确认框里「🤖 AI检查」用哪个模型；\n"
        "选「同对话」= 跟对话模型一样。可以挑个便宜/快的模型专门做审核。\n"
        "模型列表变了会自动刷新；选中的模型被删了会回退到「同对话」。"));
    reviewModelCombo->addItem(QStringLiteral("同对话"), QString());
    connect(reviewModelCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int i) {
        QComboBox *cb = reviewModelCombo;
        if (!cb) return;
        const QString v = cb->itemData(i).toString();
        if (g_config.value(QStringLiteral("ai_review_model")).toString() == v) return;
        g_config[QStringLiteral("ai_review_model")] = v;
        saveConfig();
    });
    rrow->addWidget(rlab);
    rrow->addWidget(reviewModelCombo, 1);
    v->addLayout(rrow);

    // 思考强度：写进请求体的 reasoning_effort（DeepSeek 另带 thinking 开关）
    // 「默认」= 不发任何思考参数，保持原来行为（各模型自己的默认档）
    QHBoxLayout *trow = new QHBoxLayout;
    trow->setSpacing(8);
    trow->setContentsMargins(0, 0, 0, 0);
    QLabel *tlab = new QLabel(QStringLiteral("思考"), left);
    tlab->setObjectName(QStringLiteral("aiMini"));
    tlab->setFixedWidth(30);
    QComboBox *thinkCombo = new QComboBox(left);
    thinkCombo->setObjectName(QStringLiteral("aiModel"));
    thinkCombo->setMinimumWidth(0);
    thinkCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    thinkCombo->setMinimumContentsLength(8);
    thinkCombo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    thinkCombo->setFixedHeight(28);
    thinkCombo->setToolTip(QStringLiteral(
        "模型思考（推理）的强度，下一轮请求生效：\n"
        "默认 = 不发参数，用模型自己的默认档；\n"
        "关闭 = 不思考（DeepSeek 发 thinking.disabled，其它发 reasoning_effort=none）；\n"
        "低 / 中 / 高 / 最高 = reasoning_effort low / medium / high / max。\n"
        "DeepSeek 实际只分 低 / 高 / 最高（中 会映射成 高）。\n"
        "注意：思考模式下 temperature 等参数在 DeepSeek 上不生效。"));
    thinkCombo->addItem(QStringLiteral("默认"), QStringLiteral("default"));
    thinkCombo->addItem(QStringLiteral("关闭"), QStringLiteral("off"));
    thinkCombo->addItem(QStringLiteral("低"),   QStringLiteral("low"));
    thinkCombo->addItem(QStringLiteral("中"),   QStringLiteral("medium"));
    thinkCombo->addItem(QStringLiteral("高"),   QStringLiteral("high"));
    thinkCombo->addItem(QStringLiteral("最高"), QStringLiteral("max"));
    {
        const QString cur = g_config.value(QStringLiteral("ai_think_effort")).toString().trimmed().toLower();
        const int idx = thinkCombo->findData(cur);
        thinkCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    connect(thinkCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this, thinkCombo](int i) {
        const QString v = thinkCombo->itemData(i).toString();
        const QString old = g_config.value(QStringLiteral("ai_think_effort")).toString();
        if (old == v) return;
        g_config[QStringLiteral("ai_think_effort")] = v;
        saveConfig();
    });
    trow->addWidget(tlab);
    trow->addWidget(thinkCombo, 1);
    v->addLayout(trow);

    // 上下文预算：滑块一行（拖动即改，停手 400ms 落盘；下一轮请求就生效）
    // 为什么是滑块而不是输入框：这个是"经常微调、看趋势"的参数，拖比敲键盘顺手；
    // 拖不准时点右边那个数字，能精确填（20~1000k）。
    QHBoxLayout *crow = new QHBoxLayout;
    crow->setSpacing(8);
    crow->setContentsMargins(0, 0, 0, 0);
    QLabel *clab = new QLabel(QStringLiteral("上下文"), left);
    clab->setObjectName(QStringLiteral("aiMini"));
    clab->setFixedWidth(44);

    QSlider *cslider = new QSlider(Qt::Horizontal, left);
    cslider->setRange(20, 1000);          // 单位 k token；下限与 maybeCompressContext 的 20000 对齐
    cslider->setSingleStep(10);
    cslider->setPageStep(50);
    cslider->setFixedHeight(24);
    cslider->setToolTip(QStringLiteral("整个会话超过这个量（k token）就自动压缩：\n"
                                       "清掉较早的工具调用/返回（用户和 AI 的正文保留最近 128 条）；\n"
                                       "系统提示和最近 8 条不动，完整历史另存 ai对话.完整历史.json。\n"
                                       "另外：隔超过 ai_ctx_cache_ttl 分钟（默认 10，0=关）再说也会压一次——前缀缓存已过期。\n"
                                       "参考：128k 窗口设 110 / 200k 窗口设 170 / 1M 窗口设 600~800"));

    QPushButton *cval = new QPushButton(left);
    cval->setFlat(true);
    cval->setFixedWidth(50);
    cval->setFocusPolicy(Qt::NoFocus);
    cval->setCursor(Qt::PointingHandCursor);
    cval->setStyleSheet(QStringLiteral(
        "QPushButton { color:#9A9384; font-size:12px; border:none; background:transparent; padding:0; }"
        "QPushButton:hover { color:#E08A3C; }"));
    cval->setToolTip(QStringLiteral("点一下精确输入（k token，20~1000）"));

    const int curK = qBound(20, g_config.value(QStringLiteral("ai_ctx_budget")).toInt(300000) / 1000, 1000);
    cslider->setValue(curK);
    cval->setText(QStringLiteral("%1k").arg(curK));

    // 拖动时只更新数字，停手 400ms 才写配置 —— 一次拖动会来几十个 valueChanged，
    // 每个都 saveConfig() 就是把配置文件反复重写
    QTimer *ctxSave = new QTimer(left);
    ctxSave->setSingleShot(true);
    ctxSave->setInterval(400);
    connect(ctxSave, &QTimer::timeout, this, [this, cslider]() {
        g_config[QStringLiteral("ai_ctx_budget")] = cslider->value() * 1000;
        saveConfig();
    });
    connect(cslider, &QSlider::valueChanged, this, [cval, ctxSave](int v) {
        cval->setText(QStringLiteral("%1k").arg(v));
        ctxSave->start();
    });
    // 数字可点：滑块窄（左栏最多一百来像素，1px ≈ 8k）拖不准，点它填准确值
    connect(cval, &QPushButton::clicked, this, [this, cslider, cval]() {
        bool ok = false;
        const int k = QInputDialog::getInt(
            this, QStringLiteral("上下文预算"),
            QStringLiteral("超过多少 k token 开始压缩上下文？\n\n"
                           "参考：128k 窗口 → 110；200k 窗口 → 170；1M 窗口 → 600~800。\n"
                           "压缩时清掉较早的工具调用/返回，用户和 AI 的正文保留最近 128 条；\n"
                           "系统提示与最近 8 条永远保留。"),
            cslider->value(), 20, 1000, 10, &ok);
        if (!ok) return;
        cslider->setValue(k);          // valueChanged 会顺手更新文字、并触发落盘
        cval->setText(QStringLiteral("%1k").arg(k));
        addTextEvent(MessageType::AI,
                     QStringLiteral("上下文预算已设为 %1k token（下一轮起生效；调小的话下一轮会立刻压一次）。")
                         .arg(k));
    });

    crow->addWidget(clab);
    crow->addWidget(cslider, 1);
    crow->addWidget(cval);
    v->addLayout(crow);

    // ── QQ 转发：把工作台搬到手机 QQ 私聊里用 ──
    // 填 appid + openid 后，在手机上发「切换对话模式」，之后每句话都直接交给这个工作台。
    // 回复只发「QQ 发起的那一轮」；UI 里自己打的字不回发 QQ（见 m_qqFromQq）。
    // 左栏只有两百来像素宽，两行 appid / openid 摆在这儿会挤成一坨 → 收进「设置」弹窗。
    // 这两个 QLineEdit 仍然存在（配置读写都靠它们），只是不显示在左栏上。
    qqAppidEdit = new QLineEdit(left);
    qqOpenidEdit = new QLineEdit(left);
    qqAppidEdit->hide();
    qqOpenidEdit->hide();

    QHBoxLayout *qqRow = new QHBoxLayout;
    qqRow->setSpacing(6);
    qqRow->setContentsMargins(0, 0, 0, 0);

    // 开关本体（「启用转发」）已经在设置弹窗里，左栏不再露勾选框：
    // 两百来像素宽，一个勾选框 + 一行状态就占两行。现在收成一行 —— 左边状态小字、右边「设置」。
    // qqChk 对象必须留着：配置读写、qqUpdateState 都靠 isChecked()，只是不显示。
    qqChk = new QCheckBox(QStringLiteral("转发到 QQ"), left);
    qqChk->setToolTip(QStringLiteral(
        "把工作台搬到手机 QQ 私聊：点右边「设置」填机器人 appid 和你的 openid。\n"
        "之后：你说的话全部当 AI 对话内容（不再当指令）；AI 的思考/工具/正文会发回 QQ。"));
    qqChk->hide();

    qqStateLabel = new QLabel(QString(), left);
    qqStateLabel->setObjectName(QStringLiteral("aiMini"));
    qqStateLabel->setWordWrap(false);
    qqStateLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    // 只吃剩余宽度：文字长了宁可裁掉，也别把右边的「设置」顶出栏外
    qqStateLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    qqStateLabel->setMinimumWidth(0);
    qqRow->addWidget(qqStateLabel, 1);

    QPushButton *qqCfgBtn = new QPushButton(QStringLiteral("设置"), left);
    qqCfgBtn->setObjectName(QStringLiteral("topBtn"));
    qqCfgBtn->setCursor(Qt::PointingHandCursor);
    qqCfgBtn->setFocusPolicy(Qt::NoFocus);
    qqCfgBtn->setFixedHeight(24);
    qqCfgBtn->setToolTip(QStringLiteral("机器人 appid / 你的 openid / 启用转发"));
    qqRow->addWidget(qqCfgBtn, 0);
    v->addLayout(qqRow);

    // 初值：配置里存着的（含「上次开着的，重启后接着接管」）
    qqChk->setChecked(g_config.value(QStringLiteral("ai_qq_forward")).toBool(false));
    {
        const int a = g_config.value(QStringLiteral("ai_qq_appid")).toInt(0);
        if (a > 0) qqAppidEdit->setText(QString::number(a));
        qqOpenidEdit->setText(g_config.value(QStringLiteral("ai_qq_openid")).toString().trimmed());
    }

    auto saveQqCfg = [this]() {
        g_config[QStringLiteral("ai_qq_forward")] = qqChk->isChecked();
        g_config[QStringLiteral("ai_qq_appid")] = qqAppidEdit->text().trimmed().toInt();
        g_config[QStringLiteral("ai_qq_openid")] = qqOpenidEdit->text().trimmed();
        // 关掉开关就把对话模式也撤了：不然下次一开开关，手机上还停在「每句话都进 AI」的状态
        if (!qqChk->isChecked()) g_config[QStringLiteral("ai_qq_mode")] = false;
        saveConfig();
        qqBindRouter();
    };
    // 打开开关时在对话里说明一句（勾选框、弹窗保存都走这里，别两处各写一遍）
    auto qqNotice = [this]() {
        const int a = qqAppidEdit->text().trimmed().toInt();
        const QString oid = qqOpenidEdit->text().trimmed();
        if (a <= 0 || oid.isEmpty()) {
            addTextEvent(MessageType::AI, QStringLiteral(
                "QQ 转发已打开，但 appid / openid 还没填全，暂时不会接管消息。\n"
                "点「设置」填好，再在手机 QQ 私聊机器人发「切换对话模式」就开始。"));
            return;
        }
        addTextEvent(MessageType::AI, QStringLiteral(
            "QQ 转发已开启（%1）。\n现在去手机 QQ 私聊机器人发「切换对话模式」，之后说话就会交给这里处理。")
            .arg(oid.left(10)));
        if (!m_botClients.contains(a))
            addTextEvent(MessageType::AI, QStringLiteral(
                "⚠ 机器人 %1 现在没在线：收得到 QQ 消息，但回复发不出去 —— 先去账号页把这个号登录上。")
                .arg(a));
    };

    connect(qqChk, &QCheckBox::toggled, this, [this, saveQqCfg, qqNotice](bool on) {
        Q_UNUSED(on);
        saveQqCfg();
        if (qqChk->isChecked()) qqNotice();
    });

    // 设置弹窗：appid / openid / 启用开关都在这儿，改完点保存才落配置
    connect(qqCfgBtn, &QPushButton::clicked, this, [this, saveQqCfg, qqNotice]() {
        QDialog dlg(this);
        dlg.setWindowTitle(QStringLiteral("转发到 QQ（私聊）"));
        dlg.setMinimumWidth(440);
        QVBoxLayout *dv = new QVBoxLayout(&dlg);
        dv->setSpacing(10);

        QLabel *tip = new QLabel(QStringLiteral(
            "填好机器人 appid 和你的 openid，打开开关，再在手机 QQ 【私聊】机器人发「#切换对话模式」。\n【群聊】发送【#设置会话群】\n"
            "之后你说的每句话都当 AI 对话内容（不再当指令），AI 的思考 / 工具 / 正文会发回 QQ。\n"
            "⚠ 私聊主动消息需要在机器人资料卡里把「主动消息」打开，否则 QQ 侧拒收。\n"
            "同一时刻只有一个工作台能接管（后开的顶掉先开的）。"), &dlg);
        tip->setWordWrap(true);
        tip->setObjectName(QStringLiteral("aiMini"));
        dv->addWidget(tip);

        auto cfgRow = [&dlg, dv](const QString &label, const QString &ph,
                                 const QString &val) -> QLineEdit * {
            QHBoxLayout *row = new QHBoxLayout;
            row->setSpacing(8);
            QLabel *lab = new QLabel(label, &dlg);
            lab->setObjectName(QStringLiteral("aiMini"));
            lab->setFixedWidth(80);
            // ⚠ 本文件里 QLineEdit 被宏换成了 PlaceholderLineEdit（只有 (parent) 一个构造），
            //    所以不能写 new QLineEdit(文本, parent)，要建完再 setText
            QLineEdit *e = new QLineEdit(&dlg);
            e->setText(val);
            e->setPlaceholderText(ph);
            e->setMinimumHeight(28);
            row->addWidget(lab);
            row->addWidget(e, 1);
            dv->addLayout(row);
            return e;
        };
        QLineEdit *aEdit = cfgRow(QStringLiteral("机器人 appid"),
                                  QStringLiteral("机器人号（纯数字）"), qqAppidEdit->text());
        QLineEdit *oEdit = cfgRow(QStringLiteral("你的 openid"),
                                  QStringLiteral("QQ 私聊对方的 openid"), qqOpenidEdit->text());

        QCheckBox *onChk = new QCheckBox(QStringLiteral("启用转发"), &dlg);
        onChk->setChecked(qqChk->isChecked());
        dv->addWidget(onChk);

        // 命令审核方式不在这里配：右栏输入框下面「每次询问 / 不审核 / 自动审核」下拉框就是，
        // 这里再放一份只会让人以为两处各管一半。

        QHBoxLayout *bh = new QHBoxLayout;
        bh->addStretch(1);
        QPushButton *cancelBtn = new QPushButton(QStringLiteral("取消"), &dlg);
        QPushButton *okBtn = new QPushButton(QStringLiteral("保存"), &dlg);
        okBtn->setDefault(true);
        bh->addWidget(cancelBtn);
        bh->addWidget(okBtn);
        dv->addLayout(bh);
        connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
        connect(okBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

        if (dlg.exec() != QDialog::Accepted) return;

        qqAppidEdit->setText(aEdit->text().trimmed());
        qqOpenidEdit->setText(oEdit->text().trimmed());
        {
            // 屏蔽 toggled，避免它自己 save 一遍后又和下面重复提示
            const QSignalBlocker blocker(qqChk);
            qqChk->setChecked(onChk->isChecked());
        }
        saveQqCfg();
        if (qqChk->isChecked()) qqNotice();
        else addTextEvent(MessageType::AI, QStringLiteral("QQ 转发已关闭。"));
    });

    splitter->addWidget(left);
}

// ── 输入框：直接 Ctrl+V 粘图片 ──────────────────────────────────
// QTextEdit 自己也能「粘」图，但它插的是文档内嵌资源（名字是 pasted.png 这类假路径）：
// 我们发消息时是从 toHtml() 里抠 <img src="真实路径"> 再交给 climg，假路径既发不出去，
// 重启后会话里那句 ![img](...) 也还原不了。所以在源头截下来 —— 先落成真文件，再按
// 「加图片」按钮那套标记插进去。这样粘贴、拖拽、加图片三条路出来的东西完全一致。
class AiInputEdit : public QTextEdit
{
public:
    using QTextEdit::QTextEdit;

    std::function<void(const QImage &)> onImage;        // 剪贴板里的位图（截图）
    std::function<void(const QString &)> onLocalFile;   // 拖进来的图片文件（有真实路径）

protected:
    bool canInsertFromMimeData(const QMimeData *src) const override
    {
        if (src && (src->hasImage() || hasLocalImage(src))) return true;
        return QTextEdit::canInsertFromMimeData(src);
    }

    void insertFromMimeData(const QMimeData *src) override
    {
        if (!src) { QTextEdit::insertFromMimeData(src); return; }

        // ① 本地图片文件（资源管理器拖进来 / 复制文件再粘）：直接用真实路径，不落盘
        if (hasLocalImage(src)) {
            const QList<QUrl> urls = src->urls();
            for (const QUrl &u : urls) {
                if (!u.isLocalFile()) continue;
                const QString p = u.toLocalFile();
                if (isImagePath(p) && onLocalFile) onLocalFile(p);
            }
            return;
        }

        // ② 剪贴板位图（QQ/微信截图、系统截图）。只在「没同时带文本」时接管，
        //    免得把一段带图的富文本整个变成一张图。
        if (src->hasImage() && (!src->hasText() || src->text().trimmed().isEmpty())) {
            const QImage img = qvariant_cast<QImage>(src->imageData());
            if (!img.isNull() && onImage) { onImage(img); return; }
        }

        QTextEdit::insertFromMimeData(src);
    }

    // 选中/点中图之后 Ctrl+C：默认只会给出一个 ￼(U+FFFC) 占位字符，粘到别处什么都没有，
    // 用户看到的就是「输入框里的图复制不了」。这里把图片本体塞进剪贴板。
    QMimeData *createMimeDataFromSelection() const override
    {
        QMimeData *md = QTextEdit::createMimeDataFromSelection();
        const QStringList paths = imagePathsInSelection();
        if (paths.isEmpty()) return md;
        if (!md) md = new QMimeData;

        const QImage img(paths.first());
        if (img.isNull()) return md;
        md->setImageData(img);
        QList<QUrl> urls;
        for (const QString &p : paths) urls << QUrl::fromLocalFile(QFileInfo(p).absoluteFilePath());
        md->setUrls(urls);
        return md;
    }

    void keyPressEvent(QKeyEvent *e) override
    {
        // 点一下图（没框选）就按 Ctrl+C —— 这种情况 QTextEdit 认为「没选中东西」，
        // 什么都不复制。光标前后的字符是图就把它整个复制走。
        if (e->matches(QKeySequence::Copy) && !textCursor().hasSelection()) {
            const QString p = imagePathAtCursor();
            if (!p.isEmpty() && copyImageToClipboard(p)) return;
        }
        QTextEdit::keyPressEvent(e);
    }

    void contextMenuEvent(QContextMenuEvent *e) override
    {
        // 右键菜单也补一条「复制图片」：右键点图时「复制」是灰的（没有选区），
        // 光靠 Ctrl+C 不够直观。
        QMenu *m = createStandardContextMenu();
        const QString p = imagePathAtCursor();
        if (!p.isEmpty()) {
            QAction *act = new QAction(QStringLiteral("📋 复制图片"), m);
            connect(act, &QAction::triggered, m, [p]() { copyImageToClipboard(p); });
            const QList<QAction *> acts = m->actions();
            m->insertAction(acts.isEmpty() ? nullptr : acts.first(), act);
            if (!acts.isEmpty()) m->insertSeparator(acts.first());
        }
        m->exec(e->globalPos());
        delete m;
    }

private:
    // 选区里包的图（按文档顺序）。
    QStringList imagePathsInSelection() const
    {
        QStringList out;
        const QTextCursor c = textCursor();
        if (!c.hasSelection()) return out;

        const int from = c.selectionStart(), to = c.selectionEnd();
        for (QTextBlock b = document()->findBlock(from); b.isValid() && b.position() < to; b = b.next()) {
            for (auto it = b.begin(); !it.atEnd(); ++it) {
                const QTextFragment f = it.fragment();
                if (!f.isValid() || !f.charFormat().isImageFormat()) continue;
                if (f.position() < from || f.position() >= to) continue;   // 图不在选区内
                const QString n = f.charFormat().toImageFormat().name();
                if (!n.isEmpty() && !out.contains(n)) out << n;
            }
        }
        return out;
    }

    // 光标紧挨着的图（前一个字符优先，其次后一个）。
    QString imagePathAtCursor() const
    {
        const QStringList sel = imagePathsInSelection();
        if (!sel.isEmpty()) return sel.first();

        QTextCursor probe = textCursor();
        if (probe.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor, 1)
            && probe.charFormat().isImageFormat())
            return probe.charFormat().toImageFormat().name();

        probe = textCursor();
        if (probe.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, 1)
            && probe.charFormat().isImageFormat())
            return probe.charFormat().toImageFormat().name();
        return QString();
    }

    static bool isImagePath(const QString &p)
    {
        static const QStringList exts = {
            QStringLiteral("png"),  QStringLiteral("jpg"),  QStringLiteral("jpeg"),
            QStringLiteral("bmp"),  QStringLiteral("webp"), QStringLiteral("gif"),
            QStringLiteral("tif"),  QStringLiteral("tiff")
        };
        return exts.contains(QFileInfo(p).suffix().toLower());
    }
    static bool hasLocalImage(const QMimeData *src)
    {
        if (!src || !src->hasUrls()) return false;
        const QList<QUrl> urls = src->urls();
        for (const QUrl &u : urls)
            if (u.isLocalFile() && isImagePath(u.toLocalFile())) return true;
        return false;
    }
};

// 从 QTextEdit::toHtml() 里按文档顺序抠出所有 <img src="真实路径">。
// 老写法把属性顺序和尺寸写死了（..." alt="本地图片" width="64" />），只要插入方式
// 一换（粘贴、拖拽、以后改宽度）就一张都抠不到 → 图静默丢失，只剩个 ￼。
static QStringList imgSrcsFromHtml(const QString &html)
{
    static const QRegularExpression re(QStringLiteral("<img[^>]*\\ssrc=\"([^\"]*)\""));
    QStringList out;
    auto it = re.globalMatch(html);
    while (it.hasNext()) {
        QString s = it.next().captured(1);
        s.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
        s.replace(QStringLiteral("&amp;"),  QStringLiteral("&"));
        s.replace(QStringLiteral("&lt;"),   QStringLiteral("<"));
        s.replace(QStringLiteral("&gt;"),   QStringLiteral(">"));
        out << s;
    }
    return out;
}

void AppWindow::insertImageIntoInput(const QString &path)
{
    if (!messageInput || path.isEmpty()) return;

    // 文档资源里放 128px 缩略图：否则每次重绘都要从磁盘重新解码原图，图一多就卡
    QImage img(path);
    if (!img.isNull()) {
        if (img.width() > 128) img = img.scaledToWidth(128, Qt::SmoothTransformation);
        messageInput->document()->addResource(QTextDocument::ImageResource, QUrl(path), img);
    }
    QTextCursor cursor = messageInput->textCursor();
    cursor.insertHtml(QStringLiteral("<img src=\"%1\" width=\"64\" alt=\"本地图片\" />")
                          .arg(path.toHtmlEscaped()));
    m_inputHasImage = true;
    // insertHtml 的 textChanged 在 m_inputHasImage 置位之前就发了，
    // 那时按钮会按「空输入框」判断成「中断」；这里补一次，让忙碌时正确显示「发送（排队）」。
    updateSendBtn();
}

QString AppWindow::savePastedImage(const QImage &img)
{
    // 位图没有路径，但消息里存的是 ![img](路径) —— 必须落盘，不然会话一重开图就没了。
    // 放 <exe>/tmp/ai_paste/：不脏插件目录（插件目录发出去是要给别人装的）。
    const QString dir = QDir(QCoreApplication::applicationDirPath())
                            .filePath(QStringLiteral("tmp/ai_paste"));
    if (!QDir().mkpath(dir)) return QString();

    const QString path = QDir(dir).filePath(
        QStringLiteral("paste_%1.png")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"))));
    return img.save(path, "PNG") ? path : QString();
}

// ─────────────────────────────────────────────────────────────
//  右栏：动作流 + 输入框 + 底部一行（路径 / 状态 / 开关 / 发送）
// ─────────────────────────────────────────────────────────────
void AppWindow::buildRightPanel(QSplitter *splitter)
{
    QWidget *right = new QWidget(this);
    right->setObjectName(QStringLiteral("aiRight"));

    QVBoxLayout *v = new QVBoxLayout(right);
    v->setContentsMargins(8, 0, 8, 8);
    v->setSpacing(10);

    // ── 顶部不占行：动作流从最上面开始，路径/开关都放到输入框下面那一行 ──
    // 底部「plugins\测试」路径标签已按用户要求去掉（不再创建 pathLabel）；
    // updatePathLabel() 对空指针直接返回，别处调用不用改。

    // 新建 / 打开 / 模型选择都在左栏底部（buildLeftPanel 里建）
    // 命令确认方式：g_config["ai_confirm_mode"] = ask / auto / off（默认 ask）
    // 用下拉框三选一（每次询问 / 不审核 / 自动审核），和手机 QQ「#审核」改的是同一份配置：
    //   ask = 每条命令都弹窗问 · auto = 只放行安全的（危险的才问）· off = 全放行
    {
        const QString mode = g_config.value(QStringLiteral("ai_confirm_mode")).toString();
        g_不审核   = (mode == QStringLiteral("off"));
        g_自动审核 = (mode == QStringLiteral("auto"));
    }
    confirmModeCombo = new QComboBox(right);
    confirmModeCombo->setObjectName(QStringLiteral("aiModel"));
    confirmModeCombo->setFixedHeight(28);
    confirmModeCombo->setToolTip(QStringLiteral(
        "AI 执行命令 / 跑 Python 前怎么问：\n"
        "· 每次询问：每条都弹窗确认（默认）\n"
        "· 不审核：直接跑，不再问（危险，慎用）\n"
        "· 自动审核：只放行安全的命令（读文件、git status 这类），rm / format / shutdown 等照样问"));
    confirmModeCombo->addItem(QStringLiteral("每次询问"), QStringLiteral("ask"));
    confirmModeCombo->addItem(QStringLiteral("不审核"),   QStringLiteral("off"));
    confirmModeCombo->addItem(QStringLiteral("自动审核"), QStringLiteral("auto"));
    {
        const QString mode = g_config.value(QStringLiteral("ai_confirm_mode")).toString();
        const int idx = confirmModeCombo->findData(mode.isEmpty() ? QStringLiteral("ask") : mode);
        confirmModeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    connect(confirmModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int idx) {
        if (idx < 0) return;
        const QString m = confirmModeCombo->itemData(idx).toString();
        if (m.isEmpty()) return;
        g_config[QStringLiteral("ai_confirm_mode")] = m;
        g_不审核   = (m == QStringLiteral("off"));
        g_自动审核 = (m == QStringLiteral("auto"));
        saveConfig();
    });

    // ── 动作流 ──
    m_scroll = new QScrollArea(right);
    m_scroll->setObjectName(QStringLiteral("aiScroll"));
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // 全局样式里滚动条 8px 再扣掉左右 2px margin，只剩 4px 的条，太细不好拖；
    // 这里单独把对话流滚动条加宽到 8px 可见（总宽 14px），悬停再深一点
    if (QScrollBar *vsb = m_scroll->verticalScrollBar()) {
        vsb->setStyleSheet(QStringLiteral(
            "QScrollBar:vertical { background: transparent; width: 14px; margin: 4px 3px 4px 3px; }"
            "QScrollBar::handle:vertical { background: #E0CFBB; border-radius: 4px; min-height: 40px; }"
            "QScrollBar::handle:vertical:hover { background: #CDB79F; }"
            "QScrollBar::handle:vertical:pressed { background: #C0A88E; }"
            "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
            "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }"));
    }

    m_streamHost = new QWidget(m_scroll);
    m_streamHost->setObjectName(QStringLiteral("aiStream"));
    m_streamHost->setAttribute(Qt::WA_StyledBackground, true);

    m_streamLayout = new QVBoxLayout(m_streamHost);
    m_streamLayout->setContentsMargins(14, 12, 14, 12);
    m_streamLayout->setSpacing(8);
    m_streamLayout->addStretch(1);      // 末尾弹簧：新事件插在它前面

    m_scroll->setWidget(m_streamHost);
    v->addWidget(m_scroll, 1);

    connect(m_scroll->verticalScrollBar(), &QScrollBar::valueChanged,
            this, &AppWindow::onScrollChanged);

    // ── 输入区 ──
    AiInputEdit *edit = new AiInputEdit(right);
    messageInput = edit;
    messageInput->setObjectName(QStringLiteral("aiInput"));
    // 占位提示色：Qt5 的 QSS 不支持 ::placeholder（mainwindow 里那条会被忽略），
    // 只能用 QPalette::PlaceholderText；QSS 给本控件设过样式后默认会回落到正文黑字。
    {
        QPalette pal = messageInput->palette();
        pal.setColor(QPalette::PlaceholderText, QColor(0xA3, 0x9A, 0x8A));
        messageInput->setPalette(pal);
    }
    messageInput->setPlaceholderText(QStringLiteral(
        "说说要做什么（Ctrl+Enter 发送；截图可以直接 Ctrl+V 粘进来）…"));
    messageInput->setFixedHeight(92);
    messageInput->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    messageInput->setLineWrapMode(QTextEdit::WidgetWidth);
    messageInput->setAcceptRichText(false);
    // 长文本性能：别为每个块做精确的设计度量计算，几万字时打字也不拖
    messageInput->document()->setUseDesignMetrics(true);
    // 粘贴/拖拽进来的图：位图先落盘再插，有真实路径的直接插（都走「加图片」同一套标记）
    edit->onImage = [this](const QImage &img) {
        const QString p = savePastedImage(img);
        if (p.isEmpty()) {
            addTextEvent(MessageType::AI, QStringLiteral(
                "这张粘贴的图片存不下来（%1 建不了）。可以先用「加图片」选文件。")
                .arg(QDir::toNativeSeparators(
                     QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("tmp/ai_paste")))));
            return;
        }
        insertImageIntoInput(p);
    };
    edit->onLocalFile = [this](const QString &p) { insertImageIntoInput(p); };
    v->addWidget(messageInput);

    sendimg = new QPushButton(QStringLiteral("加图片"), right);
    sendimg->setObjectName(QStringLiteral("topBtn"));
    sendimg->setCursor(Qt::PointingHandCursor);
    sendimg->setFocusPolicy(Qt::NoFocus);
    sendimg->setMinimumWidth(72);
    connect(sendimg, &QPushButton::clicked, this, [this]() {
        QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择图片"), QString(),
                                                    QStringLiteral("图片 (*.png *.jpg *.jpeg *.bmp *.webp *.gif);;所有文件 (*.*)"));
        if (path.isEmpty()) return;
        insertImageIntoInput(path);
    });

    sendBtn = new QPushButton(QStringLiteral("发送"), right);
    sendBtn->setObjectName(QStringLiteral("topBtn"));
    sendBtn->setCursor(Qt::PointingHandCursor);
    sendBtn->setFocusPolicy(Qt::NoFocus);
    sendBtn->setMinimumWidth(72);
    sendBtn->setToolTip(QStringLiteral("Ctrl+Enter 发送"));
    connect(sendBtn, &QPushButton::clicked, this, [this]() {
        // 先把输入框内容取出来（带图片时把 64px 的占位换成 ![img](路径)）
        QString text = messageInput->toPlainText().trimmed();
        if (m_inputHasImage) {          // 没插过图片就不做整篇 toHtml，长文时省一大截
            // 按文档顺序抠出 <img src="真实路径">：纯文本里每个图就是一个 ￼ 占位符，
            // 逐个换成 ![img](路径)。老写法把属性顺序写死了，粘贴/拖拽进来的图会漏。
            const QStringList list = imgSrcsFromHtml(messageInput->toHtml());
            for (const auto &t : list)
                text = subTextReplace(text, QString(QChar(0xFFFC)), "![img](" + t + ")", 1);
            text.remove(QChar(0xFFFC));     // 占位符比图多（极少见）：别把它当正文发出去
        }

        // 画图等待中：空着才是「取消画图」；打了字就走下面的排队逻辑 ——
        // 以前这里无条件 return，用户画图时打的字点发送会被直接吞掉（还顺手取消了画图）。
        if (m_drawing && text.isEmpty()) {
            m_drawCancel = true;
            return;
        }

        // 忙不忙看状态，不看按钮文字 —— 文字会跟着输入框有没有字变
        const bool busy = (m_stream != nullptr) || m_run || m_drawing;
        if (busy) {
            if (!text.isEmpty()) {
                // 有字 → 排队，不打断这一轮；跑完自动接着发（addmsg 在 stream 收尾时消费）
                addmsg += text + "\n";
                messageInput->clear();
                m_inputHasImage = false;
                updateSendBtn();
                addTextEvent(MessageType::AI, QStringLiteral(
                    "已排队：等这一轮（或画图）结束会自动发出去。\n"
                    "想立刻打断就先清空输入框，按钮会变回「中断」/「取消画图」。"));
                return;
            }
            // 空着 → 真中断
            if (m_stream) {
                m_stream->userAborted = true;
                if (m_stream->reply) m_stream->reply->abort();
                // ⚠ 不能这里 m_stream.reset()：abort 的 finished 信号是排队投递的，
                //    先 reset 会让 onStreamFinished 第一行 `if (!m_stream) return;` 直接退出 →
                //    收尾不跑、QQ 连「已中断/本轮结束」都收不到。让它自己收尾。
            } else if (m_run) {
                qxzd = true;
            }
            updateSendBtn();
            return;
        }

        if (!text.isEmpty()) {
            messageInput->clear();
            m_inputHasImage = false;
            onSendMessage_stream(text);
        }
    });

    // 输入框一有变化就刷按钮：空=中断、有字=发送（跑着的时候）
    connect(messageInput, &QTextEdit::textChanged, this, [this]() { updateSendBtn(); });

    m_statusLabel = new QLabel(QString(), right);
    m_statusLabel->setObjectName(QStringLiteral("aiStatus"));
    updateTokenStatus();      // 先把「输入 0 · 补全 0 · 缓存 -」摆上，别留空白

    // 底栏最左：当前文件夹名（只显示文件夹名，点一下打开文件夹选择）
    ClickLabel *folderLbl = new ClickLabel(right);
    folderLbl->setObjectName(QStringLiteral("aiPath"));
    folderLbl->onClick = [this]() { openFolder(); };
    pathLabel = folderLbl;
    updatePathLabel();

    // ── 输入框下面一行：当前文件夹 + 状态 + 开关/按钮 ──
    QHBoxLayout *bar = new QHBoxLayout;
    bar->setSpacing(8);
    bar->setContentsMargins(0, 0, 0, 0);
    bar->addWidget(pathLabel, 0);
    bar->addSpacing(4);
    bar->addStretch(1);
    bar->addWidget(m_statusLabel, 0);
    bar->addSpacing(2);
    bar->addWidget(confirmModeCombo);
    bar->addWidget(sendimg);
    bar->addWidget(sendBtn);
    v->addLayout(bar);

    // Ctrl+Enter 发送
    QShortcut *sendShortcut = new QShortcut(QKeySequence(Qt::CTRL + Qt::Key_Return), messageInput);
    connect(sendShortcut, &QShortcut::activated, this, [this]() { sendBtn->click(); });

    splitter->addWidget(right);
}


void AppWindow::openFolder()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择插件目录（plugin/ 或 plugins/ 里的那个文件夹）"), m_dir);
    if (dir.isEmpty()) return;

    m_dir = dir;
    if (!m_dir.endsWith('/')) m_dir += '/';

    g_config["aicode_dir"] = aiDirToStore(m_dir);   // 存相对程序目录的路径
    m_prompt_tokens = 0;
    m_prompt_tokens_details = 0;
    m_completion_tokens = 0;
    m_prompt_tokens2 = 0;
    // 换目录 = 换上下文：真实 token 基线作废
    m_lastPromptTokens = 0;
    m_lastCompletionTokens = 0;
    m_lastSentMsgCount = 0;
    m_lastChatMs = 0;
    m_prompt_tokens_details2 = 0;
    m_completion_tokens2 = 0;
    saveConfig();

    // 换了目录就等于换了插件，旧会话不再适用
    m_sessionId.clear();
    m_sessionTitle.clear();
    Folder();
}

// 路径标签：底栏左下只显示文件夹名（不再显示完整路径），点一下打开目录选择；
// 完整路径放 tooltip。
void AppWindow::updatePathLabel()
{
    if (!pathLabel) return;

    const QString full = m_dir.isEmpty() ? QStringLiteral("未选择文件夹")
                                         : QDir::toNativeSeparators(m_dir);
    const QString name = m_dir.isEmpty()
        ? full
        : QFileInfo(QDir::cleanPath(m_dir)).fileName();
    pathLabel->setToolTip(full + QStringLiteral("\n点击切换文件夹"));
    pathLabel->setText(pathLabel->fontMetrics().elidedText(
        name, Qt::ElideMiddle, 140));
}

// 发送按钮的文字/提示跟着状态走：
//   空闲            → 「发送」
//   跑着 + 输入框有字 → 「发送」（点了是排队，不打断当前这轮）
//   跑着 + 输入框空   → 「中断」（点了真断）
//   等画图          → 「取消画图」
// 以前文字恒为「中断」，只能靠点一下试出来是排队还是中断，很别扭。
void AppWindow::updateSendBtn()
{
    if (!sendBtn) return;

    const bool busy  = (m_stream != nullptr) || m_run || m_drawing;
    const bool typed = messageInput
                    && (!messageInput->toPlainText().trimmed().isEmpty() || m_inputHasImage);

    if (m_drawing && !typed) {
        sendBtn->setText(QStringLiteral("取消画图"));
        sendBtn->setToolTip(QStringLiteral("正在等画图结果，点一下取消等待（不影响这一轮对话）"));
    } else if (!busy) {
        sendBtn->setText(QStringLiteral("发送"));
        sendBtn->setToolTip(QStringLiteral("Ctrl+Enter 发送"));
    } else if (typed) {
        sendBtn->setText(QStringLiteral("发送"));
        sendBtn->setToolTip(m_drawing
            ? QStringLiteral("正在等画图结果：点一下先把这段排队，画完会自动发出去\n"
                             "（想取消画图就先清空输入框，按钮会变回「取消画图」）")
            : QStringLiteral("正在回复中：点一下先把这段排队，这一轮结束自动发出去\n"
                             "（想立刻打断就先清空输入框，按钮会变成「中断」）"));
    } else {
        sendBtn->setText(QStringLiteral("中断"));
        sendBtn->setToolTip(QStringLiteral("正在回复中：输入框空着，点一下中断这一轮"));
    }
}

// 底部 token 统计：**常显**。
// 以前只在 onStreamFinished 里写一次 → 重开程序 / 切目录 / 点历史会话全是空白。
// 现在启动、Folder()、openSession()、clearChat()、跑完一轮都走这里刷一遍，
// 而且数字本身是从会话文件里读回来的（sxw["usage"]），关掉再开也还在。
static int estMsgTokens(const QJsonObject &m);   // 定义在后面「上下文预算估算 + 压缩」一节
static qint64 estContextTokens(const QJsonArray &msgs, const QString &sysPrompt);

void AppWindow::updateTokenStatus()
{
    if (!m_statusLabel) return;

    const int inTok  = m_prompt_tokens;
    const int outTok = m_completion_tokens;
    const int hitTok = m_prompt_tokens_details;
    const double rate = inTok > 0 ? (hitTok * 100.0 / inTok) : 0.0;

    // 当前上下文长度：口径和 maybeCompressContext 一致（优先用上次真实 prompt_tokens 做基线 +
    // 之后新增消息的估算，与纯估算取大；换会话/删过消息导致基线对不上时退回纯估算）。
    // 分母是左栏「上下文」预算（ai_ctx_budget），超了下一轮就会压缩。
    int budgetTok = g_config.value(QStringLiteral("ai_ctx_budget")).toInt(300000);
    if (budgetTok < 20000) budgetTok = 20000;
    qint64 ctxTok = 0;
    {
        const QJsonArray msgs = sxw.value(QStringLiteral("messages")).toArray();
        // 含系统提示词：会话里 system 消息被清空 / 还没发过请求时，也按 buildSystemPrompt() 补算
        const qint64 estAll = estContextTokens(msgs, buildSystemPrompt());
        ctxTok = estAll;
        if (m_lastPromptTokens > 0 && m_lastSentMsgCount > 0 && m_lastSentMsgCount <= msgs.size()) {
            qint64 tail = 0;
            for (int i = m_lastSentMsgCount; i < msgs.size(); ++i)
                tail += estMsgTokens(msgs.at(i).toObject());
            const qint64 realBased = static_cast<qint64>(m_lastPromptTokens) + m_lastCompletionTokens + tail;
            if (realBased <= estAll * 3 && realBased * 3 >= estAll)
                ctxTok = qMax(realBased, estAll);
        }
    }
    // 数字格式：量在前、百分比放括号里，例如
    // 「缓存 63.2k(84.8%)」「上下文 137.2k / 300.0k (45.7%)」
    auto fmtTok64 = [](qint64 v) -> QString {
        return formatTokens(static_cast<int>(qBound<qint64>(0, v, 2147483647)));
    };
    const double ctxPct = budgetTok > 0 ? (ctxTok * 100.0 / budgetTok) : 0.0;
    const QString ctxPctTxt = QString::number(ctxPct, 'f', 1) + QStringLiteral("%");
    const QString ctxTxt = QStringLiteral("%1 (%2)").arg(fmtTok64(ctxTok), ctxPctTxt);

    // 一行放得下的紧凑写法；没数据时缓存显示「-」，别假装命中 0%
    const QString cacheTxt = inTok > 0
        ? QStringLiteral("%1(%2%)").arg(fmtTok64(hitTok),
                                        QString::number(rate, 'f', 1))
        : QStringLiteral("-");

    m_statusLabel->setText(QStringLiteral("输入 %1 · 补全 %2 · 缓存 %3 · 上下文 %4")
                               .arg(formatTokens(inTok),
                                    formatTokens(outTok),
                                    cacheTxt,
                                    ctxTxt));

    const QString rateTxt = inTok > 0 ? QStringLiteral(" = %1%").arg(QString::number(rate, 'f', 1))
                                      : QString();
    const QString ctxTip = QStringLiteral("上下文 %1 / %2 (%3)\n"
                                          "（估算：含系统提示词；上次真实 prompt_tokens + 之后新增部分；"
                                          "超过预算下一轮会自动压缩，左栏「上下文」可调）\n\n")
                               .arg(fmtTok64(ctxTok), fmtTok64(budgetTok), ctxPctTxt);
    if (m_lastUsageRaw.isEmpty()) {
        m_statusLabel->setToolTip(
            ctxTip + QStringLiteral("本次会话累计：输入 %1 · 补全 %2（合计 %3）\n"
                                    "缓存命中 %4 / 输入 %5%6\n如果你看见缓存率很低可能是断断续续对话 或者使用中转导致的\n\n"
                                    "接口这次没返回 usage 明细（连缓存字段都没有），命中率无从计算。")
                .arg(inTok).arg(outTok).arg(inTok + outTok)
                .arg(hitTok).arg(inTok).arg(rateTxt));
    } else {
        m_statusLabel->setToolTip(
            ctxTip + QStringLiteral("本次会话累计：输入 %1 · 补全 %2（合计 %3）\n"
                                    "缓存命中 %4 / 输入 %5%6\n如果你看见缓存率很低可能是断断续续对话 或者使用中转导致的\n\n"
                                    "接口原样返回的 usage：\n%7")
                .arg(inTok).arg(outTok).arg(inTok + outTok)
                .arg(hitTok).arg(inTok).arg(rateTxt,m_lastUsageRaw));
    }
}

void AppWindow::closeEvent(QCloseEvent *e)
{
    // 关窗 / 被 delete 前补一次：正在生成还没收尾的那段正文会随 _streaming 一起存下来，
    // 下次打开 Folder() 会把它接回历史（以前直接关掉，最后跑的那一段就白跑了）。
    saveSessionNow();
    QWidget::closeEvent(e);
}

void AppWindow::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    updatePathLabel();

    // 宽度变了，长文本重新换行、总高度跟着变 → 原本贴在底部的视图会「离底」。
    // 只在跟随状态下补一次（用户自己往上翻了就别把他拽回来）。
    if (zdgd && m_scroll) scrollToBottom();
}
// _state.json 里「用户明确点了新对话」的标记（value 用这个，而不是把键删掉）。
// 区别在于：键不存在 = 从没记过 → 打开时捡最近的会话；值是它 = 就是要空白。
static const char *const kSessionNewChatTag = "__new_chat__";

// 会话列表 / 会话归属比较插件目录时先归一化（大小写 / 斜杠 / 尾斜杠）。
// 注意：定义必须放在 Folder() 之前 —— 它在那里就要用（C3861 的坑踩过一次）。
static QString normPlugDir(const QString &d)
{
    if (d.trimmed().isEmpty()) return QString();
    return QDir::cleanPath(QDir(d).absolutePath()).toLower();
}

// 会话文件里的「QQ 攒着待带的文件」：读出来并存进 dst，再从请求体（sxw）里摘掉这个字段。
// 字段只留在会话文件里，绝不进 sxw —— 免得被当成未知参数发给网关。
static void takeQqPendingFiles(QJsonObject &o, QStringList &dst)
{
    const QJsonArray a = o.value(QStringLiteral("qq_pending_files")).toArray();
    for (const QJsonValue &v : a) {
        const QString p = v.toString();
        if (!p.isEmpty() && !dst.contains(p)) dst << p;
    }
    o.remove(QStringLiteral("qq_pending_files"));
}

void AppWindow::Folder()
{
    updatePathLabel();

    // 目录里那份 ai对话.json 是「这个插件上一次的上下文」—— 只在**找不到会话文件**时才会用它。
    // 真正的权威是 data/ai_sessions/<id>.json：它有 title、有几条消息、是不是当前这条，都写全了。
    QJsonObject sxwInDir;
    if (!m_dir.isEmpty()) {
        QFile file(QDir(m_dir).filePath(QStringLiteral("ai对话.json")));
        if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
            file.close();
            if (doc.isObject()) sxwInDir = doc.object();
        }
    }
    sxw = sxwInDir;
    // 目录这份是兜底副本，meta 字段不能留在请求体里
    sxw.remove(QStringLiteral("title"));
    sxw.remove(QStringLiteral("dir"));
    sxw.remove(QStringLiteral("updated"));
    sxw.remove(QStringLiteral("last_chat"));

    // 换了会话：上一条会话的真实 token 基线不再对应这批消息，清掉（否则一进来就误判超限）
    m_lastPromptTokens = 0;
    m_lastCompletionTokens = 0;
    m_lastSentMsgCount = 0;
    m_lastChatMs = 0;

    // 接上这个插件「上次写的那份会话」，没有就打开这个目录**最近修改的那一条**（左栏排第一的）。
    // ⚠ 以前这里只把 m_sessionId 从 _state.json 拿出来，sxw 却始终取自 ai对话.json ——
    //   两者可能是两条不同的会话（点过别的会话、或上一句没发出去就关了窗口）。
    //   一旦不一致，下一次 saveSession 就会把 A 的内容写进 B 的文件，B 的内容**整条被抹掉**。
    //   所以：先定会话文件，再**从该文件读内容**，绝不拿另一份来凑。
    m_sessionId.clear();
    m_sessionTitle.clear();

    QString sid, sessFile;
    bool wantBlank = false;          // 明确点过「新对话」→ 打开时给空白，不自动捡最近的会话
    if (!m_dir.isEmpty()) {
        // 配置里「最后选中的会话」优先（重启后接回上次点的那条；_state.json 丢了也还在）。
        // 只认属于当前插件目录的，跨目录点过别的会话时以会话自己的 dir 为准（构造里已按它设 m_dir）。
        const QString lastId = g_config.value(QStringLiteral("ai_last_session")).toString();
        if (lastId == QLatin1String(kSessionNewChatTag)) {
            wantBlank = true;
        } else if (!lastId.isEmpty()) {
            const QString lf = sessionsDir() + QLatin1Char('/') + lastId + QStringLiteral(".json");
            if (QFileInfo::exists(lf)) {
                QFile lq(lf);
                if (lq.open(QIODevice::ReadOnly)) {
                    const QString ld = QJsonDocument::fromJson(lq.readAll()).object()
                                           .value(QStringLiteral("dir")).toString();
                    lq.close();
                    if (ld.isEmpty() || normPlugDir(aiDirReBase(ld)) == normPlugDir(m_dir)) {
                        sid = lastId;
                        sessFile = lf;
                    }
                }
            }
        }
        if (sid.isEmpty() && !wantBlank) {
            sid = sessionIdForDir(m_dir);
            if (sid == QLatin1String(kSessionNewChatTag)) { sid.clear(); wantBlank = true; }
        }
        if (!sid.isEmpty()) {
            sessFile = sessionsDir() + QLatin1Char('/') + sid + QStringLiteral(".json");
            if (!QFileInfo::exists(sessFile)) { sid.clear(); sessFile.clear(); }
        }
        if (sid.isEmpty() && !wantBlank) {
            const QFileInfoList fs = QDir(sessionsDir())
                                         .entryInfoList(QStringList() << QStringLiteral("*.json"),
                                                        QDir::Files, QDir::Time);
            const QString want = normPlugDir(m_dir);
            for (const QFileInfo &fi : fs) {
                if (fi.fileName().startsWith(QLatin1Char('_'))) continue;      // _state.json
                QFile sf(fi.absoluteFilePath());
                if (!sf.open(QIODevice::ReadOnly)) continue;
                const QJsonObject so = QJsonDocument::fromJson(sf.readAll()).object();
                sf.close();
                if (normPlugDir(so.value(QStringLiteral("dir")).toString()) == want) {
                    sid = fi.completeBaseName();
                    sessFile = fi.absoluteFilePath();
                    break;
                }
            }
        }
    }

    // 上次崩了 / 直接关掉时，_streaming 里留着「已经生成但还没收尾」的那段正文。
    // 接回 messages 末尾（不加标记字段 —— 消息里多出未知字段，严格的网关会 400），
    // 至少那几十分钟吐出来的字不会白费。
    auto recoverHalfStream = [](QJsonObject &o) {
        const QString half = o.value(QStringLiteral("_streaming")).toString();
        o.remove(QStringLiteral("_streaming"));
        if (half.trimmed().isEmpty()) return;
        QJsonObject a;
        a[QStringLiteral("role")] = QStringLiteral("assistant");
        a[QStringLiteral("content")] = half;
        QJsonArray ms = o.value(QStringLiteral("messages")).toArray();
        ms.append(a);
        o[QStringLiteral("messages")] = ms;
        AppendEventLog(QStringLiteral("[会话] 接回上次中断的 %1 字正文").arg(half.size()));
    };

    bool loadedFromSession = false;
    if (!sid.isEmpty() && !sessFile.isEmpty()) {
        QFile sf(sessFile);
        if (sf.open(QIODevice::ReadOnly)) {
            const QJsonObject so = QJsonDocument::fromJson(sf.readAll()).object();
            sf.close();
            if (!so.isEmpty()) {
                sxw = so;
                sxw.remove(QStringLiteral("title"));
                sxw.remove(QStringLiteral("dir"));
                sxw.remove(QStringLiteral("updated"));
                sxw.remove(QStringLiteral("last_chat"));
                m_lastChatMs = so.value(QStringLiteral("last_chat")).toVariant().toLongLong();
                if (m_lastChatMs <= 0)
                    m_lastChatMs = so.value(QStringLiteral("updated")).toVariant().toLongLong();

                recoverHalfStream(sxw);

                m_sessionTitle = so.value(QStringLiteral("title")).toString();
                m_sessionId = sid;
                loadedFromSession = true;
            }
        }
    }

    // 会话文件才是准的 → 顺手把目录里那份 ai对话.json 对齐（**只在消息条数不一样时**写，
    // 免得每次打开插件都改一次文件时间）。以后即使会话文件被删，fallback 也不会捡到旧内容。
    if (loadedFromSession) {
        if (sxw.value(QStringLiteral("messages")).toArray()
            != sxwInDir.value(QStringLiteral("messages")).toArray())
            W_file(m_dir + QStringLiteral("ai对话.json"), QJsonDocument(sxw).toJson());
    } else if (sxw.contains(QStringLiteral("_streaming"))) {
        // 会话文件没了、退回目录里那份 ai对话.json 的路径：里面同样可能有半截正文
        recoverHalfStream(sxw);
    }
    if (!loadedFromSession) {
        // 退回目录副本时：最后对话时间也取这份的
        m_lastChatMs = sxwInDir.value(QStringLiteral("last_chat")).toVariant().toLongLong();
        if (m_lastChatMs <= 0)
            m_lastChatMs = sxwInDir.value(QStringLiteral("updated")).toVariant().toLongLong();
    }

    // QQ 攒着的待带文件：跟着上下文走（会话文件里存着），并从 sxw 摘掉别进请求体
    m_qqPendingFiles.clear();
    takeQqPendingFiles(sxw, m_qqPendingFiles);

    const QString model = sxw.value(QStringLiteral("model")).toString();
    {
        // 读会话摆下拉框不算「用户改模型」：别顺手改全局配置（也不能触发保存又写一遍文件）
        QSignalBlocker block(modelCombo);
        const int idx = modelCombo->findText(model);
        if (idx >= 0) modelCombo->setCurrentIndex(idx);
    }

    const QJsonObject usage = sxw.value(QStringLiteral("usage")).toObject();
    m_prompt_tokens = usage.value(QStringLiteral("prompt_tokens")).toInt();
    // 我们自己存的是数字；万一碰上接口原样塞进来的对象，也能读出来
    const QJsonValue ptdSaved = usage.value(QStringLiteral("prompt_tokens_details"));
    m_prompt_tokens_details = ptdSaved.isObject()
        ? ptdSaved.toObject().value(QStringLiteral("cached_tokens")).toInt()
        : ptdSaved.toInt();
    m_completion_tokens = usage.value(QStringLiteral("completion_tokens")).toInt();
    // 上次关闭前留下的 usage，重新打开时也把「用了多少」摆回状态条
    m_lastUsageRaw = usage.isEmpty()
        ? QString()
        : QString::fromUtf8(QJsonDocument(usage).toJson(QJsonDocument::Compact));
    updateTokenStatus();

    // 把「这个目录最后选中的会话」同步回配置（切目录 / 新对话 / 自动捡最近一条都要记），
    // 否则重启后 ai_last_session 还指着别的目录的旧会话。
    if (!m_dir.isEmpty())
        rememberSessionId(m_dir, wantBlank ? QString::fromLatin1(kSessionNewChatTag) : m_sessionId);

    renderMessages();
    reloadHistory();

    // 打开目录这一次把高亮的会话滚进视野（列表长了不然看不见「默认打开的是哪条」）。
    // 只在这里滚：平时的 reloadHistory（每轮保存都调）不滚，免得用户翻列表时被拽回来。
    if (m_histList && m_histList->currentItem())
        m_histList->scrollToItem(m_histList->currentItem(), QAbstractItemView::PositionAtCenter);
}

// 消息的 content 有两种：字符串，或者数组（多模态 / 带图：
// [{type:"text",text:...}, {type:"image_url",image_url:{url:"data:..."}}]）。
// 以前一律 .toString() —— 数组直接变成空串，打开历史看着就像「内容丢了」。
// 这里把数组拼回纯文本（图片只留一个 [图片] 占位，别把整个 base64 塞进气泡）。
static QString msgContentText(const QJsonValue &v)
{
    if (v.isString()) return v.toString();
    if (v.isArray()) {
        QStringList parts;
        for (const QJsonValue &one : v.toArray()) {
            if (one.isString()) { parts << one.toString(); continue; }
            const QJsonObject o = one.toObject();
            QString t = o.value(QStringLiteral("text")).toString();
            if (t.isEmpty()) {
                const QString type = o.value(QStringLiteral("type")).toString();
                if (type == QLatin1String("image_url") || o.value(QStringLiteral("image_url")).isObject())
                    t = QStringLiteral("[图片]");
            }
            if (!t.isEmpty()) parts << t;
        }
        return parts.join(QStringLiteral("\n"));
    }
    return v.toString();
}

// 会话标题：取第一条「真正的」用户消息前 24 字。
// ⚠ 上下文压缩会在 messages 开头插一条 role=user 的「[上下文压缩] …」说明，
// 它排在原始用户消息前面，不能把它当标题；[图片] 占位和 markdown 图片标记也去掉。
static QString deriveSessionTitle(const QJsonArray &msgs)
{
    static const QRegularExpression reMdImg(QStringLiteral(R"(!\[[^\]]*\]\([^)]*\))"));
    for (const QJsonValue &v : msgs) {
        const QJsonObject m = v.toObject();
        if (m.value(QStringLiteral("role")).toString() != QLatin1String("user")) continue;
        QString txt = msgContentText(m.value(QStringLiteral("content"))).simplified();
        if (txt.startsWith(QStringLiteral("[上下文压缩]"))) continue;
        txt.remove(reMdImg);
        txt = txt.simplified();
        if (txt.isEmpty() || txt == QStringLiteral("[图片]")) continue;
        return txt.left(24);
    }
    return QString();
}

// 把 sxw["messages"] 画成动作流：用户气泡 / AI 正文 / 工具标签
void AppWindow::renderMessages()
{
    clearStream();

    const QJsonArray msgs = sxw.value(QStringLiteral("messages")).toArray();
    if (msgs.isEmpty()) {
        if (m_dir.isEmpty()) {
            addTextEvent(MessageType::AI, QStringLiteral(
                "点左下角「＋ 新建插件」输入一个文件夹名，就建好新插件目录了；"
                "也可以点下面的「打开文件夹」选一个已有的插件。然后在输入框说要做什么。"));
        } else {
            const int nl = readNoteForPrompt(0).size();
            if (nl > 0)
                addTextEvent(MessageType::AI, QStringLiteral(
                    "这轮没有对话记录，但 AI笔记.md 里还留着 %1 字符的笔记。它不再自动进上下文，直接说一句「读一下笔记」AI 就会去读，接着往下做。").arg(nl));
            else
                addTextEvent(MessageType::AI, QStringLiteral(
                    "这个目录还没有对话记录。直接在下边说这个插件要做成什么样，AI 就动手写。"));
        }
        return;
    }

    // 工具返回按 tool_call_id 索引，渲染 tool_calls 时再回填
    QHash<QString, QString> toolResults;
    for (const QJsonValue &v : msgs) {
        const QJsonObject m = v.toObject();
        if (m.value(QStringLiteral("role")).toString() == QLatin1String("tool")) {
            toolResults.insert(m.value(QStringLiteral("tool_call_id")).toString(),
                               msgContentText(m.value(QStringLiteral("content"))));
        }
    }

    for (const QJsonValue &v : msgs) {
        const QJsonObject m = v.toObject();
        const QString role = m.value(QStringLiteral("role")).toString();

        if (role == QLatin1String("user")) {
            addTextEvent(MessageType::User, msgContentText(m.value(QStringLiteral("content"))));
        } else if (role == QLatin1String("assistant")) {
            const QString content = msgContentText(m.value(QStringLiteral("content")));
            if (!content.trimmed().isEmpty()) addTextEvent(MessageType::AI, content);

            const QJsonArray calls = m.value(QStringLiteral("tool_calls")).toArray();
            for (const QJsonValue &cv : calls) {
                const QJsonObject call = cv.toObject();
                const QJsonObject fn = call.value(QStringLiteral("function")).toObject();
                const QString name = fn.value(QStringLiteral("name")).toString();
                const QString args = fn.value(QStringLiteral("arguments")).toString();
                const QString res = toolResults.value(call.value(QStringLiteral("id")).toString());
                addToolChip(name, args, res.isEmpty() ? QStringLiteral("（历史记录里没有保存返回内容）") : res);
            }
        }
        // role == "tool" 不单独显示：内容已经挂在对应标签上了
    }

    // 先置「跟随底部」再贴底：延后贴底的回调会检查 zdgd，
    // 上一条会话如果被用户翻到中间（zdgd=false），这里不重置就永远滚不下去。
    zdgd = true;
    scrollToBottom();
}

QString listDirectoryEntries(const QString& path) {
    QDir dir(path);
    if (!dir.exists()) return QString();
    QStringList result;
    QFileInfoList infoList = dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot);
    // 排序：目录在前，文件在后（按名称）
    std::sort(infoList.begin(), infoList.end(),
              [](const QFileInfo& a, const QFileInfo& b) {
                  if (a.isDir() != b.isDir())
                      return a.isDir() > b.isDir();  // 目录优先
                  return a.fileName().compare(b.fileName(), Qt::CaseInsensitive) < 0;
              });

    const QString indent = "    ";  // 4 个空格
    for (const QFileInfo& info : std::as_const(infoList)) {
        QString name = info.fileName();
        // 过滤不需要的文件
        if (name == "ai对话.json" || name.endsWith(".tmp", Qt::CaseInsensitive))
            continue;

        QString line =   name;
        if (info.isDir()) {
            line += " <DIR>";
        } else if (info.isFile()) {
            // 显示文件大小
            line += QString(" (%1 bytes)").arg(info.size());
        }
        result.append(line);

        // 如果是 .py 文件，提取函数和类定义
        if (info.isFile() && name.endsWith(".py", Qt::CaseInsensitive)) {
            QFile file(info.absoluteFilePath());
            if (file.open(QIODevice::ReadOnly)) {
                QByteArray data = file.readAll();
                file.close();
                // 使用 QString::fromUtf8 直接转换（Qt 5/6 通用）
                QString content = QString::fromUtf8(data);

                // 正则匹配 def 或 class 定义（支持 async def）
                QRegularExpression regex(R"(^\s*(?:async\s+)?(def|class)\s+(\w+)\s*[\(:]?)");
                QStringList pyLines;
                for (const QString& line : content.split('\n')) {
                    QRegularExpressionMatch match = regex.match(line);
                    if (match.hasMatch()) {
                        // 提取类型和名称，例如 "def on_message" 或 "class MyClass"
                        QString type = match.captured(1);
                        QString name = match.captured(2);
                        pyLines.append(indent + type + " " + name);
                    }
                }
                if (!pyLines.isEmpty()) {
                    result.append(pyLines);
                }
            }
        }
    }

    return result.join("\n");
}

// ── 左栏：新建文件夹 / 历史 ──

void AppWindow::onNewSession()
{
    if (m_stream) {
        QMessageBox::information(this, QStringLiteral("稍等"),
                                 QStringLiteral("当前还有请求在跑，先点「中断」再开新会话。"));
        return;
    }

    // 新插件建在哪：当前插件目录的上一级（即插件根目录）；
    // 没有就落在「程序目录/plugins」——不用绝对路径，换 Debug/Release 都不会错位
    QString base;
    if (!m_dir.isEmpty())
        base = QFileInfo(QDir(m_dir).absolutePath()).absolutePath();
    if (base.isEmpty() || !QDir(base).exists()) {
        const QString appPlugins = QCoreApplication::applicationDirPath() + QStringLiteral("/plugins");
        base = QDir(appPlugins).exists() ? appPlugins
                                         : QCoreApplication::applicationDirPath();
    }

    // 提示里也只给相对路径（plugins / 程序目录），看着短，也跟着运行目录走
    QString baseShow = QDir::toNativeSeparators(aiDirToStore(base));
    if (baseShow.isEmpty() || baseShow == QLatin1String("."))
        baseShow = QStringLiteral("程序目录");

    bool ok = false;
    const QString input = QInputDialog::getText(
        this, QStringLiteral("新建插件文件夹"),
        QStringLiteral("插件文件夹名（建在 %1 下）:").arg(baseShow),
        QLineEdit::Normal, QString(), &ok);
    if (!ok) return;

    QString name = input.trimmed();
    if (name.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("名字为空"),
                                 QStringLiteral("要输入一个文件夹名才能建插件。"));
        return;
    }
    if (name == QLatin1String(".") || name == QLatin1String("..")) {
        QMessageBox::information(this, QStringLiteral("名字不合法"),
                                 QStringLiteral("「%1」不能作为文件夹名。").arg(name));
        return;
    }
    const QString bad = QStringLiteral("\\/:*?\"<>|");
    for (const QChar &c : name) {
        if (bad.contains(c)) {
            QMessageBox::information(this, QStringLiteral("名字不合法"),
                                     QStringLiteral("文件夹名里不能有 \\ / : * ? \" < > | 这些字符。"));
            return;
        }
    }

    const QString target = QDir(base).filePath(name);
    if (QDir(target).exists()) {
        const auto ans = QMessageBox::question(
            this, QStringLiteral("文件夹已存在"),
            QStringLiteral("%1 已经有了。\n直接进去继续？").arg(QDir::toNativeSeparators(aiDirToStore(target))),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (ans != QMessageBox::Yes) return;
    } else if (!QDir().mkpath(target)) {
        QMessageBox::warning(this, QStringLiteral("创建失败"),
                             QStringLiteral("建不了文件夹 %1，检查一下路径和权限。")
                                 .arg(QDir::toNativeSeparators(aiDirToStore(target))));
        return;
    }

    m_dir = target;
    if (!m_dir.endsWith('/')) m_dir += '/';

    g_config["aicode_dir"] = aiDirToStore(m_dir);   // 存相对程序目录的路径
    m_prompt_tokens = 0;
    m_completion_tokens = 0;
    m_prompt_tokens_details = 0;
    m_lastPromptTokens = 0;
    m_lastCompletionTokens = 0;
    m_lastSentMsgCount = 0;
    m_lastChatMs = 0;
    saveConfig();

    m_sessionId.clear();
    m_sessionTitle.clear();
    sxw = QJsonObject();

    Folder();
    if (messageInput) messageInput->setFocus();
}

// 目录行前面的 ▾/▸ 跟着展开状态走。不用 QTreeWidget 自带的箭头：
// 点自带箭头时视图会先自己展开，itemClicked 再翻一次 → 等于没反应。
static void syncHistGroupHead(QTreeWidgetItem *g)
{
    if (!g) return;
    const QString name = g->data(0, Qt::UserRole + 2).toString();
    if (name.isEmpty()) return;
    g->setText(0, (g->isExpanded() ? QStringLiteral("▾ ") : QStringLiteral("▸ ")) + name);
}

void AppWindow::onHistoryClicked(QTreeWidgetItem *item, int column)
{
    Q_UNUSED(column);
    if (!item) return;
    const QString file = item->data(0, Qt::UserRole).toString();
    if (file.isEmpty()) {                    // 目录行：点一下展开/收起
        item->setExpanded(!item->isExpanded());
        const QString key = item->data(0, Qt::UserRole + 1).toString();
        if (item->isExpanded()) m_histExpanded.insert(key);
        else                    m_histExpanded.remove(key);
        m_histInited = true;                 // 之后重建列表就按用户这个意图来
        syncHistGroupHead(item);
        return;
    }
    openSession(file);
}

// ── 历史会话：一个会话一个 json，存在 data/ai_sessions/ ──

QString AppWindow::sessionsDir()
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/data/ai_sessions");
}

// 每个插件目录「上次写到哪个会话文件」记在这（key = 归一化目录，value = sessionId）。
// 不记的话：程序一重启 m_sessionId 就空了，下次保存又新建一份时间戳文件 ——
// 会话列表里就会堆满标题一模一样的副本（就是用户看到的那个现象）。
void AppWindow::rememberSessionId(const QString &dir, const QString &id)
{
    const QString key = normPlugDir(dir);
    if (key.isEmpty()) return;

    // 同步「最后选中的会话」到配置：重启时按它恢复（跨插件目录也接得上），
    // 不只靠 _state.json（那份丢了/目录没记上时重启会退回列表第一条）。
    if (g_config.value(QStringLiteral("ai_last_session")).toString() != id) {
        g_config[QStringLiteral("ai_last_session")] = id;
        saveConfig();
    }

    QDir().mkpath(sessionsDir());
    QJsonObject st;
    QFile f(sessionsDir() + QStringLiteral("/_state.json"));
    if (f.open(QIODevice::ReadOnly)) { st = QJsonDocument::fromJson(f.readAll()).object(); f.close(); }

    if (id.isEmpty()) {
        if (!st.contains(key)) return;
        st.remove(key);
    } else {
        if (st.value(key).toString() == id) return;
        st[key] = id;
    }
    W_file(sessionsDir() + QStringLiteral("/_state.json"),
           QJsonDocument(st).toJson(QJsonDocument::Compact));
}

QString AppWindow::sessionIdForDir(const QString &dir)
{
    const QString key = normPlugDir(dir);
    if (key.isEmpty()) return QString();
    QFile f(sessionsDir() + QStringLiteral("/_state.json"));
    if (!f.open(QIODevice::ReadOnly)) return QString();
    const QJsonObject st = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    return st.value(key).toString();
}

// 「全部目录」时条目前缀用的插件名：取路径最后一段
static QString sessionFolderName(const QString &dir, const QString &fallback)
{
    QString d = dir.trimmed().isEmpty() ? fallback.trimmed() : dir.trimmed();
    if (d.isEmpty()) return QStringLiteral("?");
    d = QDir::cleanPath(d);
    const QString n = QFileInfo(d).fileName();
    if (n.isEmpty() || n == QLatin1String(".") || n == QLatin1String(".."))
        return QDir::toNativeSeparators(d);
    return n;
}

void AppWindow::reloadHistory()
{
    if (!m_histList) return;

    // 重建前先记两件事：哪些目录组是展开的、滚到哪个位置。
    // 不记的话每次重建（保存 / 新建 / 清空 / 点会话）都会回到默认展开状态 ——
    // 表现就是「点一下哪条，整个列表就展开收缩一下」。
    if (m_histInited) {
        m_histExpanded.clear();
        for (int i = 0; i < m_histList->topLevelItemCount(); ++i) {
            auto *g = m_histList->topLevelItem(i);
            if (g && g->isExpanded())
                m_histExpanded.insert(g->data(0, Qt::UserRole + 1).toString());
        }
    }
    const int scrollPos = m_histList->verticalScrollBar()
                              ? m_histList->verticalScrollBar()->value() : 0;

    m_histList->clear();

    QDir dir(sessionsDir());
    if (!dir.exists()) dir.mkpath(QStringLiteral("."));

    // 全量列出所有插件的会话，再按插件目录分组（侧栏那种「目录 → 会话」两层结构）。
    // 以前是全平铺，同名条目混成一片；只按当前目录过滤又要频繁「打开文件夹」，都不好用。
    struct Row { QString file; QString title; QString dir; QDateTime t; };
    QVector<Row> rows;

    const QFileInfoList files = dir.entryInfoList(QStringList() << QStringLiteral("*.json"),
                                                  QDir::Files, QDir::Time);
    for (const QFileInfo &fi : files) {
        if (fi.fileName().startsWith(QLatin1Char('_'))) continue;      // _state.json 不算会话
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly)) continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();

        QString title = o.value(QStringLiteral("title")).toString().trimmed();
        if (title.isEmpty() || title == QStringLiteral("未命名会话")
            || title.startsWith(QStringLiteral("[上下文压缩]"))) {
            const QString dt = deriveSessionTitle(o.value(QStringLiteral("messages")).toArray());
            title = dt.isEmpty() ? QStringLiteral("(未命名会话)") : dt;
        }
        // 列表显示「最后对话时间」而不是文件修改时间：自动保存/草稿也会动文件，
        // 老会话没有 last_chat 就退回 updated，再没有才用文件 mtime。
        qint64 ts = o.value(QStringLiteral("last_chat")).toVariant().toLongLong();
        if (ts <= 0) ts = o.value(QStringLiteral("updated")).toVariant().toLongLong();
        const QDateTime when = ts > 0 ? QDateTime::fromMSecsSinceEpoch(ts) : fi.lastModified();
        rows.append({ fi.absoluteFilePath(), title,
                      o.value(QStringLiteral("dir")).toString(), when });
    }

    // 分组：key = 归一化目录（空 = 老存档没记目录），组按最近活跃排，组内也按时间倒序
    QStringList order;
    QHash<QString, QVector<int>> groups;
    for (int i = 0; i < rows.size(); ++i) {
        const QString key = normPlugDir(rows[i].dir);
        if (!groups.contains(key)) order.append(key);
        groups[key].append(i);
    }
    // rows 本身已按时间倒序，所以 order 里第一次出现的顺序就是「最近活跃」顺序

    const QString today = QDate::currentDate().toString(QStringLiteral("yyyyMMdd"));
    const QString curDir = normPlugDir(m_dir);

    for (const QString &key : std::as_const(order)) {
        const QVector<int> &ids = groups[key];
        if (ids.isEmpty()) continue;

        // ── 目录行 ──
        const QString gdir = rows[ids.first()].dir;
        QString gname = gdir.trimmed().isEmpty() ? QStringLiteral("(未记录目录)")
                                                 : sessionFolderName(gdir, QString());
        auto *g = new QTreeWidgetItem(m_histList);
        g->setData(0, Qt::UserRole + 2, gname);         // 原名（前面的 ▾/▸ 每次按状态重写）
        g->setText(1, QStringLiteral("%1 条").arg(ids.size()));   // 不是裸数字，免得看不出是什么
        QFont gf = g->font(0);
        gf.setBold(true);
        g->setFont(0, gf);
        g->setForeground(0, QBrush(QColor(0x8A, 0x81, 0x72)));
        g->setForeground(1, QBrush(QColor(0xB3, 0xAA, 0x9A)));
        g->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        g->setFlags(g->flags() & ~Qt::ItemIsSelectable);
        g->setData(0, Qt::UserRole + 1, key);           // 记住分组键（目录），后面判断展开用
        g->setData(0, Qt::UserRole + 3, gdir);          // 原始目录（右键「打开插件目录」用）
        g->setToolTip(0, QDir::toNativeSeparators(gdir.isEmpty() ? QStringLiteral("(没有目录信息)") : gdir));

        // ── 组内会话 ──
        for (int idx : ids) {
            const Row &r = rows[idx];
            auto *it = new QTreeWidgetItem(g);
            it->setText(0, r.title);
            it->setText(1, r.t.date().toString(QStringLiteral("yyyyMMdd")) == today
                               ? r.t.toString(QStringLiteral("HH:mm"))
                               : r.t.toString(QStringLiteral("MM-dd")));
            it->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            it->setForeground(1, QBrush(QColor(0xB3, 0xAA, 0x9A)));
            it->setData(0, Qt::UserRole, r.file);
            it->setData(0, Qt::UserRole + 3, r.dir);    // 这条会话自己的插件目录
            it->setToolTip(0, QStringLiteral("%1\n%2")
                                  .arg(r.t.toString(QStringLiteral("yyyy-MM-dd HH:mm")),
                                       QDir::toNativeSeparators(r.dir.isEmpty() ? m_dir : r.dir)));
            // 目录已经不在的（插件删了 / 换构建目录）标灰，点它会提示，别让人以为是坏了
            if (!r.dir.isEmpty()
                && !QDir(aiDirReBase(r.dir)).exists()
                && !QDir(QDir::fromNativeSeparators(r.dir)).exists()) {
                it->setForeground(0, QBrush(QColor(0xAA, 0xAA, 0xAA)));
                it->setToolTip(0, it->toolTip(0) + QStringLiteral("\n（插件目录已不存在）"));
            }
            if (QFileInfo(r.file).completeBaseName() == m_sessionId)
                m_histList->setCurrentItem(it);
        }
    }

    // 展开状态：第一次建列表用默认策略（少量全展开 / 大量只展开当前插件组），
    // 之后一律沿用用户上次的展开状态，不会一操作就把列表摊开或收起来
    if (!m_histInited) {
        if (rows.size() <= 40) {
            m_histList->expandAll();
        } else if (curDir.isEmpty()) {
            m_histList->expandItem(m_histList->topLevelItem(0));
        } else {
            for (int i = 0; i < m_histList->topLevelItemCount(); ++i) {
                auto *g = m_histList->topLevelItem(i);
                if (g && g->data(0, Qt::UserRole + 1).toString() == curDir) {
                    g->setExpanded(true);
                    break;
                }
            }
        }
        m_histInited = true;
        m_histExpanded.clear();
        for (int i = 0; i < m_histList->topLevelItemCount(); ++i) {
            auto *g = m_histList->topLevelItem(i);
            if (g && g->isExpanded())
                m_histExpanded.insert(g->data(0, Qt::UserRole + 1).toString());
        }
    } else {
        for (int i = 0; i < m_histList->topLevelItemCount(); ++i) {
            auto *g = m_histList->topLevelItem(i);
            if (!g) continue;
            g->setExpanded(m_histExpanded.contains(g->data(0, Qt::UserRole + 1).toString()));
        }
    }

    // 展开状态定了再统一写 ▾/▸（expandAll 之后前缀才准）
    for (int i = 0; i < m_histList->topLevelItemCount(); ++i)
        syncHistGroupHead(m_histList->topLevelItem(i));

    // 滚动位置也放回去，别每次重建都跳回顶部
    if (m_histList->verticalScrollBar())
        m_histList->verticalScrollBar()->setValue(scrollPos);
}

// 只把某条会话高亮出来，不重建树（点会话时用，避免整树重建导致的展开/收缩 + 滚动跳动）
void AppWindow::selectSessionInTree(const QString &id)
{
    if (!m_histList || id.isEmpty()) return;
    for (int i = 0; i < m_histList->topLevelItemCount(); ++i) {
        auto *g = m_histList->topLevelItem(i);
        if (!g) continue;
        for (int j = 0; j < g->childCount(); ++j) {
            auto *it = g->child(j);
            if (!it) continue;
            if (QFileInfo(it->data(0, Qt::UserRole).toString()).completeBaseName() != id) continue;
            if (!g->isExpanded()) {
                g->setExpanded(true);
                m_histExpanded.insert(g->data(0, Qt::UserRole + 1).toString());
                m_histInited = true;
                syncHistGroupHead(g);
            }
            m_histList->setCurrentItem(it);
            m_histList->scrollToItem(it);
            return;
        }
    }
}

// ── 左栏会话树右键菜单 ──
// 会话行：打开 / 重命名 / 复制标题 / 打开插件目录 / 打开会话文件位置 / 删除（移到 _trash）
// 目录行：展开收起 / 打开插件目录 / 删除这一组
// 空白处：新对话 / 刷新
void AppWindow::onHistContextMenu(const QPoint &pos)
{
    if (!m_histList) return;

    QTreeWidgetItem *item = m_histList->itemAt(pos);
    const QString file = item ? item->data(0, Qt::UserRole).toString() : QString();
    const bool isGroup = item && file.isEmpty();     // 没存文件路径的就是目录行

    QMenu menu(this);

    if (!item) {
        // ── 空白处 ──
        menu.addAction(QStringLiteral("＋ 新对话"), this, [this]() {
            if (m_dir.isEmpty()) {
                QMessageBox::information(this, QStringLiteral("还没选目录"),
                                         QStringLiteral("先点「打开文件夹」选一个插件目录。"));
                return;
            }
            newChat();
        });
        menu.addAction(QStringLiteral("🔄 刷新列表"), this, [this]() { reloadHistory(); });
        menu.exec(m_histList->viewport()->mapToGlobal(pos));
        return;
    }

    if (isGroup) {
        // ── 目录行 ──
        const QString gdirRaw = item->data(0, Qt::UserRole + 3).toString();
        QString gdir;
        if (!gdirRaw.isEmpty()) gdir = aiDirReBase(gdirRaw);

        menu.addAction(item->isExpanded() ? QStringLiteral("▸ 收起这组")
                                         : QStringLiteral("▾ 展开这组"),
                       this, [this, item]() {
            item->setExpanded(!item->isExpanded());
            if (m_histInited) {
                const QString k = item->data(0, Qt::UserRole + 1).toString();
                if (item->isExpanded()) m_histExpanded.insert(k);
                else                    m_histExpanded.remove(k);
            }
            syncHistGroupHead(item);
        });
        menu.addSeparator();

        if (!gdir.isEmpty() && QDir(gdir).exists()) {
            menu.addAction(QStringLiteral("📂 打开插件目录"), this, [gdir]() {
                QDesktopServices::openUrl(QUrl::fromLocalFile(gdir));
            });
        }

        QStringList kids;
        for (int i = 0; i < item->childCount(); ++i) {
            const QString f = item->child(i)->data(0, Qt::UserRole).toString();
            if (!f.isEmpty()) kids << f;
        }
        QAction *delGroup = menu.addAction(
            QStringLiteral("🗑 删除这组的 %1 条会话…").arg(kids.size()), this, [this, kids]() {
            if (kids.isEmpty()) return;
            QMessageBox box(this);
            box.setIcon(QMessageBox::Warning);
            box.setWindowTitle(QStringLiteral("删除整组会话"));
            box.setText(QStringLiteral("把这一组 %1 条会话全部移到 data/ai_sessions/_trash？\n\n"
                                      "文件不会被物理删除，需要时能从 _trash 里捡回来。")
                            .arg(kids.size()));
            QPushButton *okBtn = box.addButton(QStringLiteral("全部移到 _trash"),
                                               QMessageBox::DestructiveRole);
            box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
            box.exec();
            if (box.clickedButton() == okBtn) deleteSessionFiles(kids);
        });
        delGroup->setEnabled(!kids.isEmpty());

        menu.exec(m_histList->viewport()->mapToGlobal(pos));
        return;
    }

    // ── 会话行 ──
    const QString title = item->text(0);
    const QString sdirRaw = item->data(0, Qt::UserRole + 3).toString();
    QString sdir = sdirRaw.isEmpty() ? m_dir : aiDirReBase(sdirRaw);

    menu.addAction(QStringLiteral("打开这条会话"), this, [this, file]() { openSession(file); });
    menu.addAction(QStringLiteral("✏ 重命名…"), this, [this, file]() { renameSessionFile(file); });
    menu.addAction(QStringLiteral("📋 复制标题"), this, [title]() {
        QApplication::clipboard()->setText(title);
    });
    menu.addSeparator();

    if (!sdir.isEmpty() && QDir(sdir).exists()) {
        menu.addAction(QStringLiteral("📂 打开插件目录"), this, [sdir]() {
            QDesktopServices::openUrl(QUrl::fromLocalFile(sdir));
        });
    }
    menu.addAction(QStringLiteral("📄 打开会话文件位置"), this, [file]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(file).absolutePath()));
    });
    menu.addSeparator();

    menu.addAction(QStringLiteral("🗑 删除这条会话…"), this, [this, file, title]() {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(QStringLiteral("删除会话"));
        box.setText(QStringLiteral("把「%1」移到 data/ai_sessions/_trash？\n\n"
                                   "文件不会被物理删除，需要时能从 _trash 里捡回来。\n"
                                   "插件目录里的 ui.py、manifest.json 这些一个都不动。")
                        .arg(title));
        QPushButton *okBtn = box.addButton(QStringLiteral("移到 _trash"),
                                           QMessageBox::DestructiveRole);
        box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() == okBtn) deleteSessionFiles(QStringList() << file);
    });

    menu.exec(m_histList->viewport()->mapToGlobal(pos));
}

// 会话文件移到 data/ai_sessions/_trash（不物理删：删错了还能捡回来）
void AppWindow::deleteSessionFiles(const QStringList &files)
{
    if (files.isEmpty()) return;

    const QString trash = sessionsDir() + QStringLiteral("/_trash");
    if (!QDir().mkpath(trash)) {
        QMessageBox::warning(this, QStringLiteral("删除失败"),
                             QStringLiteral("建不了回收目录：%1").arg(QDir::toNativeSeparators(trash)));
        return;
    }

    QStringList moved, failed;
    for (const QString &f : files) {
        if (!QFile::exists(f)) continue;
        const QFileInfo fi(f);
        QString dst = trash + QLatin1Char('/') + fi.fileName();
        for (int n = 2; QFile::exists(dst); ++n) {      // 同名文件（同一秒开了两条）加后缀，别覆盖
            dst = trash + QLatin1Char('/') + fi.completeBaseName()
                + QStringLiteral("_%1.").arg(n) + fi.suffix();
        }
        if (QFile::rename(f, dst)) {
            moved << fi.fileName();
        } else if (QFile::copy(f, dst) && QFile::remove(f)) {   // 跨盘时 rename 会失败
            moved << fi.fileName();
        } else {
            failed << fi.fileName();
        }
    }

    // 删掉的里面有当前正在写的这条 → 只清 id，不清上下文：
    // 接着聊会另存成新记录，已经打出来的内容不会凭空丢
    bool hitCurrent = false;
    if (!m_sessionId.isEmpty()) {
        for (const QString &f : files) {
            if (QFileInfo(f).completeBaseName() == m_sessionId) { hitCurrent = true; break; }
        }
    }
    if (hitCurrent) {
        m_sessionId.clear();
        m_sessionTitle.clear();
        if (!m_dir.isEmpty()) rememberSessionId(m_dir, QString());
    }

    reloadHistory();

    QString msg = QStringLiteral("已移到 _trash：%1 条").arg(moved.size());
    if (!failed.isEmpty())
        msg += QStringLiteral("；%1 条没删成（可能被占用）：%2")
                   .arg(failed.size()).arg(failed.join(QStringLiteral("、")));
    if (hitCurrent)
        msg += QStringLiteral("\n当前这条被删了，接着聊会另存为一条新记录（内容没丢）。");
    addTextEvent(MessageType::AI, msg);
}

// 改会话标题（只改 json 里的 title，不碰消息）
void AppWindow::renameSessionFile(const QString &file)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, QStringLiteral("重命名失败"),
                             QStringLiteral("读不了会话文件：%1").arg(QDir::toNativeSeparators(file)));
        return;
    }
    QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    f.close();

    QString cur = o.value(QStringLiteral("title")).toString().trimmed();
    if (cur.isEmpty()) cur = QFileInfo(file).completeBaseName();

    bool ok = false;
    const QString t = QInputDialog::getText(this, QStringLiteral("重命名会话"),
                                            QStringLiteral("新标题："), QLineEdit::Normal, cur, &ok)
                          .trimmed();
    if (!ok || t.isEmpty() || t == cur) return;

    o[QStringLiteral("title")] = t.left(80);            // 太长的标题在左栏也显示不下

    QFile w(file);
    if (!w.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, QStringLiteral("重命名失败"),
                             QStringLiteral("写不进：%1").arg(QDir::toNativeSeparators(file)));
        return;
    }
    const QByteArray bytes = QJsonDocument(o).toJson(QJsonDocument::Indented);
    const qint64 wrote = w.write(bytes);
    w.flush();
    w.close();
    if (wrote != bytes.size()) {
        QMessageBox::warning(this, QStringLiteral("重命名失败"),
                             QStringLiteral("只写进 %1 / %2 字节，文件可能被占用。")
                                 .arg(wrote).arg(bytes.size()));
        return;
    }

    // 是当前这条 → 内存里的标题跟着改，否则下次保存又把旧标题写回去
    if (!m_sessionId.isEmpty() && QFileInfo(file).completeBaseName() == m_sessionId)
        m_sessionTitle = o.value(QStringLiteral("title")).toString();

    reloadHistory();
}

// 落盘前的「内容指纹」：只取条数和各段长度，不拼内容（几 MB 的 base64 拼一次就够贵了）。
// 流式期间每 5 秒排一次落盘，靠它把「内容没变」的写盘直接跳过。
static QString sessionSign(const QJsonObject &o)
{
    const QJsonArray msgs = o.value(QStringLiteral("messages")).toArray();
    QString sig = QString::number(msgs.size());
    sig += QLatin1Char('|');
    sig += o.value(QStringLiteral("model")).toString();   // 只换模型也要能写盘（否则静默保存会跳过）
    sig += QLatin1Char('|');
    const QJsonArray pf = o.value(QStringLiteral("qq_pending_files")).toArray();
    for (const QJsonValue &v : std::as_const(pf)) {
        sig += QLatin1Char('#');
        sig += v.toString();
    }
    sig += QLatin1Char('|');
    sig += QString::number(o.value(QStringLiteral("_streaming")).toString().size());
    for (const QJsonValue &v : std::as_const(msgs)) {
        const QJsonObject m = v.toObject();
        sig += QLatin1Char(',');
        sig += QString::number(m.value(QStringLiteral("content")).toString().size());
        const QJsonArray tc = m.value(QStringLiteral("tool_calls")).toArray();
        if (!tc.isEmpty()) {
            sig += QLatin1Char('/');
            for (const QJsonValue &t : std::as_const(tc))
                sig += QString::number(t.toObject().value(QStringLiteral("function")).toObject()
                                           .value(QStringLiteral("arguments")).toString().size());
        }
    }
    return sig;
}

void AppWindow::saveSession(bool quiet)
{
    if (m_dir.isEmpty()) return;
    if (m_savingNow) return;                     // 信号重入就别套娃
    m_savingNow = true;
    struct Reset { bool *b; ~Reset() { *b = false; } } reset{&m_savingNow};

    QDir().mkpath(sessionsDir());

    const bool newSession = m_sessionId.isEmpty();   // 这条会话是这一轮才建出来的
    if (newSession)
        m_sessionId = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));

    if (m_sessionTitle.isEmpty() || m_sessionTitle == QStringLiteral("未命名会话")
        || m_sessionTitle.startsWith(QStringLiteral("[上下文压缩]"))) {
        // 用户消息的 content 现在是数组（climg 总是拼成 [{type:text,text:...}, ...]），
        // 以前直接 .toString() 对数组恒为空 → 每条新会话都叫「未命名会话」。
        // 走 deriveSessionTitle：自动跳过压缩说明、去掉图片标记。
        const QString t = deriveSessionTitle(sxw.value(QStringLiteral("messages")).toArray());
        m_sessionTitle = t.isEmpty() ? QStringLiteral("未命名会话") : t;
    }
    if (m_sessionTitle.isEmpty()) m_sessionTitle = QStringLiteral("未命名会话");

    QJsonObject out = sxw;
    out[QStringLiteral("title")] = m_sessionTitle;
    out[QStringLiteral("dir")] = m_dir;
    out[QStringLiteral("updated")] = QDateTime::currentMSecsSinceEpoch();
    // 最后对话时间：不是「文件保存时间」（草稿/自动保存也会改 updated），
    // 而是最后一次真正发出请求的时间。用来判断服务商的前缀缓存是否已过期。
    if (m_lastChatMs > 0) out[QStringLiteral("last_chat")] = m_lastChatMs;

    // QQ 发来、还没跟着真正问题一起带进上下文里的文件（重启后还在；发送时会被拼进正文并清空）
    if (!m_qqPendingFiles.isEmpty()) {
        QJsonArray pf;
        for (const QString &p : m_qqPendingFiles) pf.append(p);
        out[QStringLiteral("qq_pending_files")] = pf;
    } else {
        out.remove(QStringLiteral("qq_pending_files"));
    }

    // 正在生成、还没写进 messages 的那段正文：存到 _streaming 里（**不进 messages** ——
    // 消息里多出未知字段，严格的网关会直接 400）。重开时由 Folder() 接回历史。
    // 已经落地过（收起时 onStreamFinished 把它 append 进 messages 了）就不再重复存一份。
    QString draft;
    if (m_stream && !m_stream->accumulatedContent.isEmpty()) {
        const QJsonArray ms = sxw.value(QStringLiteral("messages")).toArray();
        bool already = false;
        if (!ms.isEmpty()) {
            const QJsonObject last = ms.at(ms.size() - 1).toObject();
            already = last.value(QStringLiteral("role")).toString() == QLatin1String("assistant")
                      && last.value(QStringLiteral("content")).toString() == m_stream->accumulatedContent;
        }
        if (!already) draft = m_stream->accumulatedContent;
    }
    if (draft.isEmpty()) out.remove(QStringLiteral("_streaming"));
    else                 out[QStringLiteral("_streaming")] = draft;

    // 内容一模一样就别再写一遍（一轮收尾会被 saveSession + callback 各调一次）
    const QString sign = sessionSign(out);
    if (quiet && !newSession && sign == m_saveSign) return;

    const QString sessPath = sessionsDir() + QLatin1Char('/') + m_sessionId + QStringLiteral(".json");

    // 兜底防呆：目标会话本来有消息、而现在内存里一条都没有 → 先把原文件抄进 _trash 再覆盖。
    // 正常路径不会走到（Folder() 一定会把内容读进来），这是防止再出现「打开就发一句，整条会话没了」。
    {
        const int nNow = sxw.value(QStringLiteral("messages")).toArray().size();
        if (nNow == 0 && QFileInfo::exists(sessPath)) {
            QFile old(sessPath);
            if (old.open(QIODevice::ReadOnly)) {
                const int nOld = QJsonDocument::fromJson(old.readAll()).object()
                                     .value(QStringLiteral("messages")).toArray().size();
                old.close();
                if (nOld > 0) {
                    QDir().mkpath(sessionsDir() + QStringLiteral("/_trash"));
                    const QString bak = sessionsDir() + QStringLiteral("/_trash/") + m_sessionId
                                        + QLatin1Char('-')
                                        + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))
                                        + QStringLiteral(".json");
                    if (QFile::copy(sessPath, bak))
                        AppendEventLog(QStringLiteral("[会话] 覆盖了带 %1 条消息的会话，原文件已备份到 %2")
                                           .arg(nOld).arg(bak));
                }
            }
        }
    }

    const QByteArray bytes = QJsonDocument(out).toJson(QJsonDocument::Indented);
    W_file(sessPath, bytes);
    m_saveSign = sign;

    // 插件目录里那份照旧写：换机器 / 重装框架时还能拿回来（同一份字节，不重复序列化）
    W_file(m_dir + QStringLiteral("ai对话.json"), bytes);

    // 记住「这个插件写到哪个会话文件」，重启后接着覆盖它，不再新建同名副本
    rememberSessionId(m_dir, m_sessionId);

    // 左栏历史树不跟着每轮重建（会打断用户正在点的东西）；新建会话时必须刷一次，不然列表里没有它
    if (!quiet || newSession) reloadHistory();
}

// 排完活立刻落盘（AI 每轮回复落地时、退出时用）
void AppWindow::saveSessionNow()
{
    saveSession(true);
}

void AppWindow::openSession(const QString &file)
{
    if (m_stream) {
        if (m_qqNoDialog) { m_qqNoDialogErr = QStringLiteral("当前还有请求在跑，等这一轮结束再切会话"); return; }
        QMessageBox::information(this, QStringLiteral("稍等"),
                                 QStringLiteral("当前还有请求在跑，先点「中断」再切会话。"));
        return;
    }

    // ⚠ 切走之前先把内存里的当前会话落盘！内存里的 sxw 可能比磁盘新：
    //   轮末 removeimg() 剥过图、或排队消息/压缩刚改过 messages 还没写到本次会话文件。
    //   不存的话切回来读到旧文件 → 上下文和刚才内存里的不一样 → prompt 前缀缓存整段 miss。
    if (!m_dir.isEmpty() && !m_sessionId.isEmpty() && sxw.contains(QStringLiteral("messages")))
        saveSessionNow();

    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        if (m_qqNoDialog) m_qqNoDialogErr = QStringLiteral("会话文件打不开：%1").arg(QFileInfo(file).fileName());
        return;
    }
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    f.close();

    // 会话属于哪个插件目录：先确认目录还在，再动状态。
    // 以前是「找不到就把 m_dir 清空」，点一条别的插件的旧记录后当前工作目录就没了。
    const QString dir = o.value(QStringLiteral("dir")).toString();
    QString targetDir = m_dir;
    if (!dir.isEmpty()) {
        const QString nd = aiDirReBase(dir);   // 老会话里的绝对路径可能指向别的构建目录
        if (!QDir(nd).exists()) {
            if (m_qqNoDialog) {
                m_qqNoDialogErr = QStringLiteral("这条会话的插件目录不在了：%1")
                                      .arg(QDir::toNativeSeparators(nd));
                return;
            }
            QMessageBox::warning(this, QStringLiteral("目录找不到了"),
                                 QStringLiteral("这条会话属于：\n%1\n\n但这个文件夹现在不存在"
                                                "（换过构建目录、或插件被删了）。\n"
                                                "先用「打开文件夹」选一下新位置，再点它。")
                                     .arg(QDir::toNativeSeparators(nd)));
            return;
        }
        targetDir = nd;
    }
    const bool dirChanged = normPlugDir(targetDir) != normPlugDir(m_dir);

    m_sessionId = QFileInfo(file).completeBaseName();
    m_sessionTitle = o.value(QStringLiteral("title")).toString();

    m_dir = targetDir;
    if (!m_dir.isEmpty() && !m_dir.endsWith('/')) m_dir += '/';

    sxw = o;
    sxw.remove(QStringLiteral("title"));
    sxw.remove(QStringLiteral("dir"));
    sxw.remove(QStringLiteral("updated"));
    sxw.remove(QStringLiteral("last_chat"));
    sxw.remove(QStringLiteral("_streaming"));   // 半截正文草稿字段，不是请求体的一部分
    // QQ 攒着待带的文件跟着这条会话走（切会话就换成它自己的），字段从 sxw 摘掉
    m_qqPendingFiles.clear();
    takeQqPendingFiles(sxw, m_qqPendingFiles);
    // 最后对话时间（没有就退回保存时间）：切回来隔太久 → 下次发之前先压缩
    m_lastChatMs = o.value(QStringLiteral("last_chat")).toVariant().toLongLong();
    if (m_lastChatMs <= 0)
        m_lastChatMs = o.value(QStringLiteral("updated")).toVariant().toLongLong();

    // 换了会话：上一条会话的真实 token 基线不再对应这批消息，清掉
    // （和 Folder() 里一样；不清的话压缩判定会拿旧会话的 prompt_tokens 当参考）
    m_lastPromptTokens = 0;
    m_lastCompletionTokens = 0;
    m_lastSentMsgCount = 0;

    const QString model = sxw.value(QStringLiteral("model")).toString();
    {
        QSignalBlocker block(modelCombo);      // 同上：只摆显示，别改全局 aicode_model
        const int idx = modelCombo->findText(model);
        if (idx >= 0) modelCombo->setCurrentIndex(idx);
    }

    // 每个会话各存一份 usage：切过去就换成它的数字，别把上一个会话的用量留在状态条上
    const QJsonObject usage = sxw.value(QStringLiteral("usage")).toObject();
    m_prompt_tokens = usage.value(QStringLiteral("prompt_tokens")).toInt();
    const QJsonValue ptdSaved = usage.value(QStringLiteral("prompt_tokens_details"));
    m_prompt_tokens_details = ptdSaved.isObject()
        ? ptdSaved.toObject().value(QStringLiteral("cached_tokens")).toInt()
        : ptdSaved.toInt();
    m_completion_tokens = usage.value(QStringLiteral("completion_tokens")).toInt();
    m_lastUsageRaw = usage.isEmpty()
        ? QString()
        : QString::fromUtf8(QJsonDocument(usage).toJson(QJsonDocument::Compact));
    updateTokenStatus();

    updatePathLabel();

    // 切到某个历史会话 = 这个插件以后就接着写它
    // 树里所有目录的会话本来就都列着，不用重建 —— 只把选中项挪过去，
    // 重建会让整棵树闪一下、展开状态和滚动位置也跟着乱。
    rememberSessionId(m_dir, m_sessionId);
    selectSessionInTree(m_sessionId);

    renderMessages();

    // 跨插件点会话：工作目录跟着换了，记进配置（重启还是这个插件），并且明确说一声
    if (dirChanged && !m_dir.isEmpty()) {
        g_config["aicode_dir"] = aiDirToStore(m_dir);
        saveConfig();
        addTextEvent(MessageType::AI, QStringLiteral("已切到插件目录：%1（点的是它的历史会话）")
                                          .arg(QDir::toNativeSeparators(aiDirToStore(m_dir))));
    }
}

void AppWindow::内置函数(const QString &Nmae,const QString &remark,const QStringList &params)
{

    QJsonObject functionObj;
    functionObj["name"] = Nmae;
    functionObj["description"] = remark;

    QJsonObject parameters;
    parameters["type"] = "object";
    QJsonObject properties;
    QJsonArray required;

    int paramIndex = 1;
    for (const QString &paramName : params) {
        if (paramName.isEmpty()) {
            break;
        }
        QString pKey = QString("p%1").arg(paramIndex);
        QJsonObject paramDef;
        paramDef["type"] = "string";
        paramDef["description"] = paramName;
        properties[pKey] = paramDef;
        required.append(pKey);
        ++paramIndex;
    }

    if (!properties.isEmpty()) {
        parameters["properties"] = properties;
        parameters["required"] = required;
        functionObj["parameters"] = parameters;
    } else {
        functionObj["parameters"] = QJsonObject(); // 无参数时留空对象
    }

    QJsonObject toolObj;
    toolObj["type"] = "function";
    toolObj["function"] = functionObj;
    m_fun.append(toolObj);
}

void AppWindow::内置函数()
{
    内置函数("get_doc", "取文档（rules 和常用 API 已在系统提示里，不用取）：main=msg 字段+main.py 模板 / events=事件名 / sdk=完整接口 / button=按钮参数。别一次全取",
             {"文档名 main/events/sdk/button 可空=列目录"});
    内置函数("write_note", "写插件目录 AI笔记.md（不进上下文，清上下文也不丢；开工先 read_file 读它）。只记结论：需求、接口约定、踩坑、下一步",
             {"笔记内容 一行一条", "模式 空=追加 / replace=整份重写 / clear=清空"});
    内置函数("draw_image", "画图，存进插件目录并返回相对路径（别编 base64）；给 p4 就是改图。失败会带接口原始返回，据此换模型或改提示词，别原样重试",
             {"提示词 越具体越好", "保存路径 空=assets/draw_时间.png",
              "比例 16:9、9:16、1:1、方图、横图、竖图；空=默认",
              "参考图 可空 路径或 http，多张逗号分隔，最多 4 张",
              "张数 空=1 最多 4，多张自动加 _2 _3"});
    内置函数("list_files", "列目录（递归 12 层、默认最多 1000 条，带大小，py 会列 def/class 和行号）。p1 可给子目录 / .. / ~ / 绝对路径。★ 文件多时用 p2 过滤或 p3=dirs",
             {"目录 空=插件根目录", "扩展名 如 py,json", "模式 dirs=只列当层文件夹", "最多条数 空=1000 最多2000"});
    内置函数("read_file", "读文件：默认按文本（p2 起始行 / p3 行数）；p4=hex/base64 按字节读（p2 起始字节 / p3 字节数）",
             {"文件路径 相对插件目录或绝对路径", "起始行/字节 空=1/0",
              "行数 空=400 最多2000；字节数 空=256 最多4096", "格式 空=文本 / hex / base64"});
    内置函数("grep_files", "搜内容或文件名，返回 文件:行号:内容。p1 前缀可叠加：re:=正则、name:=文件名、files:=只回文件名、count:=每个文件命中数",
             {"搜索内容（可带前缀）", "目录或单个文件 空=插件根", "扩展名 如 py,json", "上下文行数 0-5"});
    内置函数("edit_lines", "按行改文件：第 N-M 行整段替换（p3 空=删）。优先 p2 锚点 \"def a~def b\"（按内容找区间，结束锚点保留，右半空=到文件尾）；用行号时必带 p4 原文校验",
             {"文件路径", "行号（12 / 12-20）或 锚点 \"def a~def b\"", "新内容 空=删除这些行", "校验原文 可空"});
    内置函数("edit_file", "替换原文（默认须唯一，多处会报错）；p4 可填第 N 处或 all；p2 以 re: 开头按正则，p3 可用 \\1 回引。小改用这个，别整份重写",
             {"文件路径", "原文 逐字一致 含缩进；re:=正则", "新内容 空=删除", "第几处 空=唯一 / N / all"});
    内置函数("w_file", "整份写文件（不存在就建，父目录自动建）。⚠ p1 路径 p2 内容，别传反；改几行用 edit_file / edit_lines",
             {"文件路径", "文件内容"});
    内置函数("delete_file", "删除文件", {"文件路径"});
    内置函数("append_file", "文件末尾追加（不存在就创建）", {"文件路径","追加文本"});

    内置函数("LoadPlugin", "加载/重载插件（默认当前插件），返回自检报告：实际注册的指令、被跳过的规则、认领的定时任务；异常会带 traceback",
             {"目标插件 空=当前插件；填插件名 / 关键字 / id（也可填插件目录）"});
    内置函数("uninstall_Plugin", "卸载插件（默认当前插件）", {"目标插件 空=当前插件；填插件名 / 关键字 / id"});
    内置函数("testplugin", "用模拟消息真跑插件，并把它要发的消息拦下来一起返回。p1 多行=连续多条（同一用户/群）；某轮换发送者写「u:openid 正文」；测别的插件填 p7",
             {"指令 一行一句=一轮，多轮多行", "发送者 openid 空=默认", "群 openid 空=默认",
              "权限 1超管/2机器人管理/3群主/4群管理/5代管/6群成员 空=1", "昵称 空=可省",
              "事件类型 空=GROUP_AT_MESSAGE_CREATE", "目标插件 空=当前插件；填插件名或关键字"});
    内置函数("read_log", "读日志。来源：事件=框架日志（载入失败 / Python 报错 / 发送失败），运行=插件 print 和异常堆栈",
             {"关键字 空=不过滤", "最近多少条 空=80 最多500", "来源 空=都看 / event 或 事件 / print 或 运行"});
    内置函数("run_python", "执行 python，捕获 print+堆栈。插件目录在 sys.path，可写 `from plugin import db`。⚠ 不改工作目录：读写文件用 plugin_path(\"data/x.json\") 或 _ai_work 拼路径；别写 return",
             {"python代码 用 print 输出", "插件目录 空=当前插件"});
    内置函数("pypip", "安装 requirements.txt 里的库", {"无参数"});
    内置函数("sqlite", "查 sqlite：p2 写 SQL 或 .tables / .schema；相对路径先按插件目录找，再按 exe 目录",
             {"库文件路径 如 data/game.db", "SQL 或 .tables / .schema", "最多行数 空=30"});
    内置函数("w_files", "一次写多个文件：p1 = JSON 数组 [{\"path\":\"main.py\",\"content\":\"...\"}]",
             {"JSON 数组字符串"});
    内置函数("pycheck", "整个目录 py_compile 语法检查，输出 文件:行号:错误 + 总数", {"子目录 空=插件根"});
    内置函数("cmd_conflicts", "查现有插件占用的指令（做公共指令前先看一眼）", {"关键字 空=全部；只筛含它的"});
    内置函数("snapshot", "给插件目录打快照（改大文件前），对应左栏「代码备份」", {"备注 空=可省"});
    内置函数("text_width", "估文字在手机群聊卡片是否折行（[按钮]() 按整体算）", {"文本 可含换行和 [按钮]()", "每行宽度 px 空=300"});
    内置函数("run_timer", "列当前插件定时任务（api.add_timer）；p1=序号 立刻执行那一条", {"序号或关键字 空=只列出"});
    内置函数("manage_timer", "管理「订阅…/定时」任务（按 appid 存）。p1=list/get/add/update/enable/disable/delete；p2=appid；p3=mark 或 1 起序号（list 时当关键字筛）；p4=字段 JSON。"
                             "字段：remark、time（\"8,10\"=每天8:10，多条用 |，格式 年,月,日,时,分 可省高位，-3=每3小时）、reply（文本或 #python 代码）、"
                             "executeCount（-1 无限）、executeType（0 每群一次 默认 / 1 只一次）、role（0 开发者 / 1 管理员 / 2 所有人 默认）、enabled、"
                             "addCmd/cancelCmd、addReply/cancelReply（python）。update 只传要改的字段；add 必填 time+reply",
                         {"操作 list/get/add/update/enable/disable/delete", "appid 必填", "mark 或序号 空=list筛选",
                          "字段 JSON add必填 update按需"});
    内置函数("manage_qa", "管理「问答」关键词规则（按 appid 存，顺序即优先级）。p1=list/get/add/update/enable/disable/delete；p2=appid；p3=序号或关键词（list 时当关键字筛）；p4=字段 JSON。"
                          "字段：keywords（||| 分隔或数组）、matchType（0 精确 / 1 指令头 / 2 包含 默认）、reply（文本或 #python 代码）、"
                          "forbidden（任一出现即不触发，||| 分隔或数组）、enabled、cans（参数数量，仅类型1）、err（参数不符回复，仅类型1）。"
                          "update 只传要改的字段；add 必填 keywords+reply",
                     {"操作 list/get/add/update/enable/disable/delete", "appid 必填", "序号或关键词 空=list筛选",
                      "字段 JSON add必填 update按需"});

    内置函数("getFunctionCode", "读 py 文件里某个函数的代码", {"py文件名","函数名","类名 可空"});
    内置函数("replaceFunction", "替换 py 文件里某个函数的代码", {"py文件名","函数名","新代码","类名 可空"});

    内置函数("byss","必应搜索，返回标题+链接+摘要", {"搜索关键词","页码 空=1"});
    内置函数("llwye","浏览网页。p2=提取提示词（交模型只回结果）；留空回正文 md。p4 模式：css=选择器 / re=正则 / rehtml=正则(源码) / table / links / links=all / json / site / force；"
                        "p5=续读偏移（css/table/links/re 时为跳过条数）。p1 多行=批量；同 URL 没变只回一句、变了只回 diff",
                     {"链接 多行=批量",
                      "提取要求 可空 想看什么；空=读正文",
                      "最大字符 空=60000 最小200",
                      "模式或选择器 可空=正文；也可直接填数字=续读偏移",
                      "续读起点 空=0 字符偏移"});
    内置函数("exec_cmd", "执行命令（已 cd 到插件目录），返回 stdout+stderr；别跑交互式命令", {"命令","超时秒 空=60 最多600"});
    内置函数("loadimg", "把本地图片载入上下文，之后能直接看到；一次最多 4 张，大图自动缩",
                        {"图片路径 多张换行分隔",
                         "清晰度 low（≈85 token/张 看大概）/ high（≈1000+ 读文字细节）/ auto 默认"});
}

QString onMessageReceived2(const MessageEvent &msg,int i);

QString browseWeb(const QString &urlString);

// 按 UTF-8 读整份文本（读不到就给空串，diff 里就当成「新文件」）
static QString readAllTextUtf8(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
    QTextStream in(&f);
#if QT_VERSION >= QT_VERSION_CHECK(6,0,0)
    in.setEncoding(QStringConverter::Utf8);
#else
    in.setCodec("UTF-8");
#endif
    const QString s = in.readAll();
    f.close();
    return s;
}

// 临时文件 → 目标文件 的覆盖改名。
// ⚠ Windows 上目标文件只要被任何句柄打开着（哪怕只是 open(d,"r") 没关），
//   MoveFileEx（QFile::rename 用的就是它）就一律拒绝对：WinError 5 拒绝访问。
//   而同一时刻 CopyFileW 往往还能覆盖成功（对方以 FILE_SHARE_READ|WRITE 打开时）。
//   所以这里三级降级：原子改名 → CopyFileW → 原地截断写。
//   三级全败才报错，并且**保留 temp**（内容在里面，不至于白写）。
static bool replaceFileByTemp(const QString &tmpPath, const QString &path, QString *err)
{
    // 1) 原子改名：目标不存在 / 没被占用时最干净
    if (QFile::rename(tmpPath, path)) return true;

    QString why = QStringLiteral("改名覆盖失败");
#ifdef Q_OS_WIN
    // 2) Windows：允许覆盖已存在的目标
    {
        const QString s = QDir::toNativeSeparators(tmpPath);
        const QString d = QDir::toNativeSeparators(path);
        if (::CopyFileW(reinterpret_cast<const wchar_t *>(s.utf16()),
                        reinterpret_cast<const wchar_t *>(d.utf16()), FALSE)) {
            QFile::remove(tmpPath);
            return true;
        }
        why += QStringLiteral(" / CopyFile 也失败 WinError %1").arg(::GetLastError());
    }
#endif

    // 3) 最后兜底：不换 inode，直接把 temp 的内容原地写回去
    {
        QFile src(tmpPath);
        if (src.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = src.readAll();
            src.close();

            // 原地截断写会先毁掉原内容：先把原文件读进内存（<=8MB），万一写失败再尽力写回
            QByteArray original;
            bool haveOriginal = false;
            {
                const QFileInfo ofi(path);
                if (ofi.exists() && ofi.size() <= 8 * 1024 * 1024) {
                    QFile ob(path);
                    if (ob.open(QIODevice::ReadOnly)) {
                        original = ob.readAll();
                        haveOriginal = true;
                        ob.close();
                    }
                }
            }
            auto restoreOriginal = [&]() {
                if (!haveOriginal) return;
                QFile rb(path);
                if (rb.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    rb.write(original);
                    rb.flush();
                    rb.close();
                }
            };

            QFile dst(path);
            if (dst.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                qint64 w = 0;
                while (w < bytes.size()) {
                    const qint64 n = dst.write(bytes.constData() + w, bytes.size() - w);
                    if (n <= 0) break;
                    w += n;
                }
                const bool flushed = dst.flush();
                const QFile::FileError fe = dst.error();
                const QString feStr = dst.errorString();
                dst.close();

                if (w == bytes.size() && flushed && fe == QFile::NoError
                    && QFileInfo(path).size() == bytes.size()) {
                    QFile::remove(tmpPath);
                    return true;
                }
                restoreOriginal();          // 写废了就把原内容还回去
                why += QStringLiteral(" / 原地写只落 %1/%2 字节%3")
                           .arg(w).arg(bytes.size())
                           .arg(feStr.isEmpty() ? QString() : QStringLiteral("（%1）").arg(feStr));
            } else {
                why += QStringLiteral(" / 原地写打不开：%1").arg(dst.errorString());
            }
        } else {
            why += QStringLiteral(" / 连临时文件都读不出来：%1").arg(src.errorString());
        }
    }

    if (err) *err = QStringLiteral("%1；内容已暂存在 %2").arg(why, tmpPath);
    return false;
}

// 写文本（UTF-8），写完必须**校验真的落盘了**。
// ⚠ 三个坑，之前都踩过：
//   ① 用 QTextStream 写，然后 `file.close()` 抢在它析构之前调 → QTextStream 那十几 KB
//      缓冲会在 close **之后**才 flush 到已关闭的设备：小文件一个字写不进去（0 字节）、
//      大文件丢尾部，可工具还老老实实报「写入成功」。
//   ② 直接 open(Truncate) 目标文件：一旦中途写失败，原内容已经被清空，救不回来。
//   ③ 整份写完后 QFile::rename 覆盖目标 —— 目标被别处打开着就 WinError 5，全盘写不了
//      （2026-12-10 实测：新建能成功、覆盖必失败）。改名走 replaceFileByTemp 三级降级。
//   另外 append 也不再用 Append 打开目标（占用时报 UnspecifiedError「Unknown error」），
//   改成「读原字节 + 拼接」后和整份覆盖走同一条路。
static bool writeTextFileChecked(const QString &path, const QString &text, bool append,
                                 QString *err = nullptr, qint64 *wroteBytes = nullptr)
{
    QByteArray bytes = text.toUtf8();
    qint64 appendedBytes = bytes.size();

    // append：读原字节拼到前面（文件不存在就当新建）
    if (append && QFileInfo::exists(path)) {
        QFile old(path);
        if (!old.open(QIODevice::ReadOnly)) {
            // 读不出来就别当新建 —— 否则整份覆盖会把原内容吞掉
            if (err) *err = QStringLiteral("原文件读不出来，不敢追加（读失败就写等于覆盖）：%1")
                                .arg(old.errorString());
            if (wroteBytes) *wroteBytes = 0;
            return false;
        }
        const QByteArray head = old.readAll();
        old.close();
        if (!head.isEmpty()) {
            bytes = head + bytes;
            appendedBytes = bytes.size() - head.size();
        }
    }

    const QString tmpPath = path + QStringLiteral(".qctmp");
    QFile::remove(tmpPath);                      // 上次失败留下的临时文件

    QFile f(tmpPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (err) *err = QStringLiteral("建不了临时文件 %1：%2").arg(tmpPath, f.errorString());
        if (wroteBytes) *wroteBytes = 0;
        return false;
    }

    qint64 wrote = 0;
    while (wrote < bytes.size()) {
        const qint64 n = f.write(bytes.constData() + wrote, bytes.size() - wrote);
        if (n <= 0) break;                       // -1 出错 / 0 写不动，别再死循环
        wrote += n;
    }

    const bool flushed = f.flush();
    const QFile::FileError fe = f.error();       // close() 会把 error 清掉，先取
    const QString feStr = f.errorString();
    f.close();

    if (wroteBytes) *wroteBytes = append ? appendedBytes : wrote;

    if (wrote != bytes.size() || !flushed || fe != QFile::NoError
        || QFileInfo(tmpPath).size() != bytes.size()) {
        if (err) {
            *err = !feStr.isEmpty() ? feStr
                                    : QStringLiteral("只写入 %1/%2 字节").arg(wrote).arg(bytes.size());
        }
        QFile::remove(tmpPath);                  // 临时文件清掉，原文件仍在
        return false;
    }

    const bool moved = replaceFileByTemp(tmpPath, path, err);
    if (!moved && wroteBytes) *wroteBytes = 0;   // 没落到目标就别报「落了 N 字节」
    return moved;
}

// ── 工作笔记：插件目录下的 AI笔记.md ──
// 清空按钮只清 messages，笔记文件留着；每轮把笔记拼进系统提示，AI 就能接上上次的进度
static QString aiNoteFile(const QString &dir)
{
    return QDir(dir).filePath(QStringLiteral("AI笔记.md"));
}

QString AppWindow::readNoteForPrompt(int maxChars) const
{
    if (m_dir.isEmpty()) return QString();
    const QString path = aiNoteFile(m_dir);
    if (!QFileInfo::exists(path)) return QString();

    const QString all = readAllTextUtf8(path).trimmed();
    if (all.isEmpty()) return QString();
    if (maxChars <= 0 || all.size() <= maxChars) return all;

    return QStringLiteral("（笔记太长，这里只带最后 %1 字；要看全文用 read_file 读 AI笔记.md）\n…\n")
               .arg(maxChars)
           + all.right(maxChars);
}

QString AppWindow::buildSystemPrompt()
{
    // ⚠ 这里必须**永远返回同一份文本**。
    // system 是 messages[0]，缓存是「从第 1 个 token 起的最长公共前缀」，
    // 以前把实时文件目录（带 bytes 大小）和笔记拼进来，AI 每写一次文件 system 就变，
    // 整段 2M 历史从 system 中间就开始 re-miss，命中率直接掉到 0。
    // 现在目录/笔记都让 AI 自己调 list_files / read_file 读，system 保持静态。
    return g_system;
}

// ⚠ 工具参数在 schema 里全声明成 string，直接 `obj["p2"].toInt()` 对字符串恒返回 0，
// 导致 read_file 的「起始行/行数」、byss 的页码一直静默失效。统一走这里取。
// 工具里的路径解析：相对路径按插件目录（m_dir）走，也允许 `..`、绝对路径和 `~`。
// 2026-12-14 之前一律 QDir(m_dir).filePath(p) —— 列目录/读文件全被锁死在插件目录里。
// ⚠ 写文件（w_file/edit_file）不走这里，写仍然只落插件目录。
static QString resolveToolPath(const QString &base, const QString &p)
{
    if (p.isEmpty()) return base;
    const QString t = p;
    if (t == QLatin1String("~")) return QDir::cleanPath(QDir::homePath());
    if (t.startsWith(QLatin1String("~/")) || t.startsWith(QLatin1String("~\\")))
        return QDir::cleanPath(QDir::homePath() + t.mid(1));
    if (QDir::isAbsolutePath(t)) {
        // `/plugins/<目录>/…` 是网页/发布页风格路径，不是磁盘绝对路径 → 挂到程序目录下试
        QString s = QDir::fromNativeSeparators(t);
        while (s.startsWith(QLatin1Char('/'))) s.remove(0, 1);
        const int pi = s.indexOf(QStringLiteral("plugins/"), 0, Qt::CaseInsensitive);
        if ((pi == 0 || (pi > 0 && s.at(pi - 1) == QLatin1Char('/')))
            && s.mid(pi + 8).contains(QLatin1Char('/'))) {
            const QString cand = QDir::cleanPath(QCoreApplication::applicationDirPath()
                                                 + QLatin1Char('/') + s.mid(pi));
            if (QFileInfo::exists(cand) || !QFileInfo::exists(t)) return cand;
        }
        return QDir::cleanPath(t);
    }
    return QDir::cleanPath(QDir(base).filePath(t));
}

static int argInt(const QJsonObject &o, const QString &key, int def = 0)
{
    const QJsonValue v = o.value(key);
    if (v.isDouble()) return v.toInt();
    const QString s = v.toString().trimmed();
    bool ok = false;
    const int n = s.toInt(&ok);
    return ok ? n : def;
}

// ⚠ 模型不一定按 p1/p2 传参：它会照 description 自己起语义名（path / content / old_string …）。
// 这时 `obj["p2"]` 是空串 —— 「ui.py 被写空」「写到一半说参数顺序问题」都是这么来的。
// 这里在分发前把常见的语义键补回 pN。
static QJsonObject normalizeToolArgs(const QString &name, const QJsonObject &in)
{
    QJsonObject o = in;

    auto hasVal = [&o](const QString &k) {
        const QJsonValue v = o.value(k);
        return !(v.isUndefined() || v.isNull() || v.toVariant().toString().isEmpty());
    };
    auto fill = [&](const QString &slot, const QStringList &aliases) {
        if (hasVal(slot)) return;
        for (const QString &a : aliases) {
            if (hasVal(a)) {
                o.insert(slot, o.value(a).toVariant().toString());
                return;
            }
        }
    };

    const QStringList pathNames = QStringList()
        << QStringLiteral("path") << QStringLiteral("file") << QStringLiteral("filepath")
        << QStringLiteral("file_path") << QStringLiteral("filename") << QStringLiteral("target");
    const QStringList textNames = QStringList()
        << QStringLiteral("content") << QStringLiteral("text") << QStringLiteral("code")
        << QStringLiteral("data") << QStringLiteral("body") << QStringLiteral("value");

    if (name == QLatin1String("get_doc")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("doc") << QStringLiteral("topic")
                                                 << QStringLiteral("name") << QStringLiteral("section")
                                                 << QStringLiteral("key") << QStringLiteral("type")
                                                 << QStringLiteral("kind") << QStringLiteral("which")
                                                 << QStringLiteral("文档") << QStringLiteral("文档名")
                                                 << QStringLiteral("模块") << QStringLiteral("主题"));
    } else if (name == QLatin1String("w_file") || name == QLatin1String("append_file")) {
        fill(QStringLiteral("p1"), pathNames);
        fill(QStringLiteral("p2"), textNames);
    } else if (name == QLatin1String("edit_file")) {
        fill(QStringLiteral("p1"), pathNames);
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("old_string") << QStringLiteral("old")
                                                 << QStringLiteral("original") << QStringLiteral("search")
                                                 << QStringLiteral("find"));
        fill(QStringLiteral("p3"), QStringList() << QStringLiteral("new_string") << QStringLiteral("new")
                                                 << QStringLiteral("replacement") << textNames);
        fill(QStringLiteral("p4"), QStringList() << QStringLiteral("occurrence") << QStringLiteral("index")
                                                 << QStringLiteral("nth"));
    } else if (name == QLatin1String("edit_lines")) {
        fill(QStringLiteral("p1"), pathNames);
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("lines") << QStringLiteral("line")
                                                 << QStringLiteral("range") << QStringLiteral("lineno"));
        fill(QStringLiteral("p3"), textNames);
    } else if (name == QLatin1String("read_file")) {
        fill(QStringLiteral("p1"), pathNames);
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("start") << QStringLiteral("start_line")
                                                 << QStringLiteral("offset") << QStringLiteral("start_byte")
                                                 << QStringLiteral("byte_offset"));
        fill(QStringLiteral("p3"), QStringList() << QStringLiteral("count") << QStringLiteral("lines")
                                                 << QStringLiteral("limit") << QStringLiteral("bytes")
                                                 << QStringLiteral("length") << QStringLiteral("size"));
        fill(QStringLiteral("p4"), QStringList() << QStringLiteral("format") << QStringLiteral("encoding")
                                                 << QStringLiteral("enc") << QStringLiteral("mode")
                                                 << QStringLiteral("as") << QStringLiteral("view")
                                                 << QStringLiteral("kind"));
    } else if (name == QLatin1String("delete_file")) {
        fill(QStringLiteral("p1"), pathNames);
    } else if (name == QLatin1String("list_files")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("dir") << QStringLiteral("subdir")
                                                 << QStringLiteral("path"));
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("ext") << QStringLiteral("extension")
                                                 << QStringLiteral("exts") << QStringLiteral("suffix"));
        fill(QStringLiteral("p3"), QStringList() << QStringLiteral("mode") << QStringLiteral("only")
                                                 << QStringLiteral("type") << QStringLiteral("kind"));
        fill(QStringLiteral("p4"), QStringList() << QStringLiteral("max") << QStringLiteral("limit")
                                                 << QStringLiteral("count"));
    } else if (name == QLatin1String("draw_image")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("prompt") << QStringLiteral("description")
                                                 << QStringLiteral("desc") << QStringLiteral("text"));
        fill(QStringLiteral("p2"), QStringList(pathNames) << QStringLiteral("save_path")
                                                          << QStringLiteral("savepath")
                                                          << QStringLiteral("output"));
        fill(QStringLiteral("p3"), QStringList() << QStringLiteral("size") << QStringLiteral("resolution")
                                                 << QStringLiteral("dimensions") << QStringLiteral("aspect_ratio")
                                                 << QStringLiteral("aspect") << QStringLiteral("ratio"));
        // 参考图：模型可能给单张字符串，也可能给 JSON 数组 ["a.png","b.png"]（多张图生图）——
        // 数组统一拼成逗号分隔，再交给 splitRefImages 逐张读成 data URL。
        if (!hasVal(QStringLiteral("p4"))) {
            const QStringList refKeys = QStringList()
                << QStringLiteral("p4") << QStringLiteral("参考图") << QStringLiteral("参考")
                << QStringLiteral("reference") << QStringLiteral("reference_image")
                << QStringLiteral("ref_image") << QStringLiteral("ref") << QStringLiteral("refs")
                << QStringLiteral("image") << QStringLiteral("images") << QStringLiteral("input_image")
                << QStringLiteral("source") << QStringLiteral("base_image") << QStringLiteral("origin")
                << QStringLiteral("image_url") << QStringLiteral("image_urls") << QStringLiteral("urls");
            for (const QString &k : refKeys) {
                const QJsonValue v = o.value(k);
                if (v.isUndefined() || v.isNull()) continue;
                QString s;
                if (v.isArray()) {
                    QStringList parts;
                    for (const QJsonValue &iv : v.toArray()) {
                        QString t = iv.toString().trimmed();
                        if (t.isEmpty() && iv.isObject())
                            t = iv.toObject().value(QStringLiteral("url")).toString().trimmed();
                        if (!t.isEmpty()) parts << t;
                    }
                    s = parts.join(QLatin1Char(','));
                } else {
                    s = v.toVariant().toString().trimmed();
                }
                if (!s.isEmpty()) { o.insert(QStringLiteral("p4"), s); break; }
            }
        }
        // 张数：n / count / 张数 等别名都归到 p5
        fill(QStringLiteral("p5"), QStringList() << QStringLiteral("n") << QStringLiteral("count")
                                                 << QStringLiteral("num") << QStringLiteral("number")
                                                 << QStringLiteral("数量") << QStringLiteral("张数")
                                                 << QStringLiteral("张"));
    } else if (name == QLatin1String("grep_files")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("pattern") << QStringLiteral("query")
                                                 << QStringLiteral("keyword") << QStringLiteral("search"));
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("dir") << QStringLiteral("path")
                                                 << QStringLiteral("file") << QStringLiteral("filepath")
                                                 << QStringLiteral("file_path") << QStringLiteral("filename"));
        fill(QStringLiteral("p3"), QStringList() << QStringLiteral("ext") << QStringLiteral("extension")
                                                 << QStringLiteral("glob") << QStringLiteral("type")
                                                 << QStringLiteral("suffix"));
    } else if (name == QLatin1String("testplugin")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("text") << QStringLiteral("message")
                                                 << QStringLiteral("msg") << QStringLiteral("command")
                                                 << QStringLiteral("cmds") << QStringLiteral("messages"));
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("user") << QStringLiteral("openid")
                                                 << QStringLiteral("user_id") << QStringLiteral("sender"));
        fill(QStringLiteral("p3"), QStringList() << QStringLiteral("group") << QStringLiteral("groupid")
                                                 << QStringLiteral("group_openid") << QStringLiteral("conv"));
        fill(QStringLiteral("p4"), QStringList() << QStringLiteral("role") << QStringLiteral("member_role")
                                                 << QStringLiteral("permission"));
        fill(QStringLiteral("p5"), QStringList() << QStringLiteral("nickname") << QStringLiteral("nick"));
        fill(QStringLiteral("p6"), QStringList() << QStringLiteral("event") << QStringLiteral("msgtype")
                                                 << QStringLiteral("msg_type") << QStringLiteral("type"));
        fill(QStringLiteral("p7"), QStringList() << QStringLiteral("plugin") << QStringLiteral("plugin_name")
                                                 << QStringLiteral("target") << QStringLiteral("target_plugin"));
    } else if (name == QLatin1String("run_python")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("code") << QStringLiteral("python")
                                                 << QStringLiteral("script") << QStringLiteral("source"));
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("dir") << QStringLiteral("cwd")
                                                 << QStringLiteral("workdir") << QStringLiteral("path"));
    } else if (name == QLatin1String("llwye")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("url") << QStringLiteral("link"));
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("prompt") << QStringLiteral("提示词")
                                                 << QStringLiteral("提取要求") << QStringLiteral("question")
                                                 << QStringLiteral("ask") << QStringLiteral("extract")
                                                 << QStringLiteral("query") << QStringLiteral("keyword")
                                                 << QStringLiteral("kw") << QStringLiteral("search"));
        fill(QStringLiteral("p3"), QStringList() << QStringLiteral("max_chars") << QStringLiteral("maxchars")
                                                 << QStringLiteral("chars") << QStringLiteral("limit"));
        fill(QStringLiteral("p4"), QStringList() << QStringLiteral("mode") << QStringLiteral("directive")
                                                 << QStringLiteral("selector") << QStringLiteral("css")
                                                 << QStringLiteral("rule") << QStringLiteral("command")
                                                 << QStringLiteral("action") << QStringLiteral("op"));
        fill(QStringLiteral("p5"), QStringList() << QStringLiteral("offset") << QStringLiteral("start")
                                                 << QStringLiteral("skip") << QStringLiteral("from"));
    } else if (name == QLatin1String("read_log")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("keyword") << QStringLiteral("filter")
                                                 << QStringLiteral("query") << QStringLiteral("search"));
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("lines") << QStringLiteral("count")
                                                 << QStringLiteral("limit") << QStringLiteral("tail"));
        fill(QStringLiteral("p3"), QStringList() << QStringLiteral("source") << QStringLiteral("type")
                                                 << QStringLiteral("from"));
    } else if (name == QLatin1String("sqlite")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("db") << QStringLiteral("database")
                                                 << QStringLiteral("path") << QStringLiteral("file"));
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("sql") << QStringLiteral("query")
                                                 << QStringLiteral("statement"));
        fill(QStringLiteral("p3"), QStringList() << QStringLiteral("limit") << QStringLiteral("rows")
                                                 << QStringLiteral("count"));
    } else if (name == QLatin1String("w_files")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("files") << QStringLiteral("items")
                                                 << QStringLiteral("data"));
    } else if (name == QLatin1String("snapshot")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("reason") << QStringLiteral("note")
                                                 << QStringLiteral("remark"));
    } else if (name == QLatin1String("run_timer")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("index") << QStringLiteral("id")
                                                 << QStringLiteral("keyword") << QStringLiteral("remark"));
    } else if (name == QLatin1String("manage_timer")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("action") << QStringLiteral("op")
                                                 << QStringLiteral("operation") << QStringLiteral("cmd")
                                                 << QStringLiteral("操作"));
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("appid") << QStringLiteral("app_id")
                                                 << QStringLiteral("bot") << QStringLiteral("bot_appid"));
        fill(QStringLiteral("p3"), QStringList() << QStringLiteral("mark") << QStringLiteral("id")
                                                 << QStringLiteral("index") << QStringLiteral("key")
                                                 << QStringLiteral("任务号") << QStringLiteral("序号"));
        fill(QStringLiteral("p4"), QStringList() << QStringLiteral("fields") << QStringLiteral("data")
                                                 << QStringLiteral("json") << QStringLiteral("task")
                                                 << QStringLiteral("config") << QStringLiteral("参数"));
    } else if (name == QLatin1String("manage_qa")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("action") << QStringLiteral("op")
                                                 << QStringLiteral("operation") << QStringLiteral("cmd")
                                                 << QStringLiteral("操作"));
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("appid") << QStringLiteral("app_id")
                                                 << QStringLiteral("bot") << QStringLiteral("bot_appid"));
        fill(QStringLiteral("p3"), QStringList() << QStringLiteral("index") << QStringLiteral("id")
                                                 << QStringLiteral("key") << QStringLiteral("keyword")
                                                 << QStringLiteral("序号") << QStringLiteral("规则号"));
        fill(QStringLiteral("p4"), QStringList() << QStringLiteral("fields") << QStringLiteral("data")
                                                 << QStringLiteral("json") << QStringLiteral("rule")
                                                 << QStringLiteral("config") << QStringLiteral("参数"));
    } else if (name == QLatin1String("cmd_conflicts")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("keyword") << QStringLiteral("command")
                                                 << QStringLiteral("cmd") << QStringLiteral("search"));
    } else if (name == QLatin1String("text_width")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("text") << QStringLiteral("content")
                                                 << QStringLiteral("message"));
        fill(QStringLiteral("p2"), QStringList() << QStringLiteral("width") << QStringLiteral("px")
                                                 << QStringLiteral("max_width"));
    } else if (name == QLatin1String("pycheck")) {
        fill(QStringLiteral("p1"), QStringList() << QStringLiteral("dir") << QStringLiteral("path")
                                                 << QStringLiteral("subdir"));
    }
    return o;
}

// ---------- 二进制 / 文件头工具（read_file 的 hex、base64 模式用） ----------
// 只认「够特殊」的魔数，不搞 libmagic：目的是让 AI 一眼看出这文件大概是什么。
static QString sniffHeadFormat(const QByteArray &b)
{
    if (b.isEmpty()) return QStringLiteral("空文件");
    auto at = [&b](int off, const char *sig, int n) -> bool {
        return b.size() >= off + n && b.mid(off, n) == QByteArray::fromRawData(sig, n);
    };
    auto ub = [&b](int i) -> quint8 { return quint8(b.at(i)); };

    if (at(0, "\x89PNG\r\n\x1a\n", 8))               return QStringLiteral("PNG 图片");
    if (at(0, "\xFF\xD8\xFF", 3))                    return QStringLiteral("JPEG 图片");
    if (at(0, "GIF87a", 6) || at(0, "GIF89a", 6))    return QStringLiteral("GIF 图片");
    if (at(0, "BM", 2) && b.size() > 14)             return QStringLiteral("BMP 图片（可能）");
    if (at(0, "RIFF", 4) && at(8, "WEBP", 4))        return QStringLiteral("WebP 图片");
    if (at(0, "RIFF", 4) && at(8, "WAVE", 4))        return QStringLiteral("WAV 音频");
    if (at(0, "RIFF", 4) && at(8, "AVI ", 4))        return QStringLiteral("AVI 视频");
    if (at(0, "II*\x00", 4) || at(0, "MM\x00*", 4))  return QStringLiteral("TIFF 图片");
    if (at(0, "OggS", 4))                            return QStringLiteral("Ogg 容器（音频/视频）");
    if (at(0, "fLaC", 4))                            return QStringLiteral("FLAC 无损音频");
    if (at(0, "MThd", 4))                            return QStringLiteral("MIDI 音频");
    if (at(0, "ID3", 3))                             return QStringLiteral("MP3 音频");
    if (b.size() > 2 && ub(0) == 0xFF && (ub(1) & 0xE0) == 0xE0)
                                                     return QStringLiteral("MP3 音频（帧同步，可能）");
    if (at(0, "FLV\x01", 4))                         return QStringLiteral("FLV 视频");
    if (at(4, "ftyp", 4))                            return QStringLiteral("MP4/MOV/HEIC（ISO BMFF 容器）");
    if (at(0, "\x1A\x45\xDF\xA3", 4))                return QStringLiteral("Matroska/WebM 容器");
    if (at(0, "PK\x03\x04", 4) || at(0, "PK\x05\x06", 4) || at(0, "PK\x07\x08", 4))
                                                     return QStringLiteral("ZIP 容器（zip/jar/docx/xlsx/apk 都可能）");
    if (at(0, "Rar!\x1A\x07", 5))                    return QStringLiteral("RAR 压缩包");
    if (at(0, "7z\xBC\xAF\x27\x1C", 6))              return QStringLiteral("7z 压缩包");
    if (at(0, "\x1F\x8B", 2))                        return QStringLiteral("gzip 压缩流");
    if (at(0, "BZh", 3))                             return QStringLiteral("bzip2 压缩流");
    if (at(0, "\xFD" "7zXZ\x00", 6))                 return QStringLiteral("xz 压缩流");
    if (at(0, "\x28\xB5\x2F\xFD", 4))                return QStringLiteral("zstd 压缩流");
    if (at(0, "%PDF", 4))                            return QStringLiteral("PDF 文档");
    if (at(0, "\x7F" "ELF", 4))                      return QStringLiteral("ELF 可执行/共享库（Linux）");
    if (at(0, "MZ", 2))                              return QStringLiteral("Windows PE（exe/dll，MZ 头）");
    if (at(0, "\xCA\xFE\xBA\xBE", 4))                return QStringLiteral("Java class");
    if (at(0, "SQLite format 3\x00", 16))            return QStringLiteral("SQLite 数据库");
    if (at(0, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)) return QStringLiteral("OLE 复合文档（老 doc/xls/msi）");
    if (at(257, "ustar", 5))                         return QStringLiteral("tar 归档");
    if (at(0, "\xEF\xBB\xBF", 3))                    return QStringLiteral("UTF-8 BOM 文本");
    if (at(0, "\xFF\xFE", 2))                        return QStringLiteral("UTF-16 LE 文本");
    if (at(0, "\xFE\xFF", 2))                        return QStringLiteral("UTF-16 BE 文本");
    if (at(0, "#!", 2))                              return QStringLiteral("脚本（#! 开头）");
    if (at(0, "<?xml", 5))                           return QStringLiteral("XML 文本");
    if (at(0, "<!DOCTYPE", 9) || at(0, "<!doctype", 9) || at(0, "<html", 5))
                                                     return QStringLiteral("HTML 文本");

    // 没命中魔数：按可打印比例猜一把
    int printable = 0;
    const int n = qMin(b.size(), 512);
    for (int i = 0; i < n; ++i) {
        const quint8 c = quint8(b.at(i));
        if (c == 0) return QStringLiteral("二进制（含 NUL 字节，格式未识别）");
        if ((c >= 0x20 && c < 0x7F) || c == '\n' || c == '\r' || c == '\t' || c >= 0x80) ++printable;
    }
    if (n > 0 && printable >= n * 95 / 100) return QStringLiteral("文本（无已知魔数）");
    return QStringLiteral("二进制（格式未识别）");
}

// 16 字节一行：偏移 + 十六进制 + |ASCII|，和 hexdump -C 一个样子
static QString hexDumpBytes(const QByteArray &d, qint64 baseOff)
{
    const int W = 16;
    QString out;
    out.reserve(d.size() * 5 + 64);
    for (int i = 0; i < d.size(); i += W) {
        const int n = qMin(W, d.size() - i);
        out += QString::asprintf("%08llx  ", static_cast<unsigned long long>(baseOff + i));
        QString ascii;
        ascii.reserve(W);
        for (int j = 0; j < W; ++j) {
            if (j < n) {
                const quint8 c = quint8(d.at(i + j));
                out += QString::asprintf("%02x ", c);
                ascii += (c >= 0x20 && c < 0x7F) ? QChar(ushort(c)) : QLatin1Char('.');
            } else {
                out += QStringLiteral("   ");
            }
            if (j == W / 2 - 1) out += QLatin1Char(' ');
        }
        out += QLatin1Char('|') + ascii + QStringLiteral("|\n");
    }
    return out;
}

// 工具返回值进上下文前统一截断：一次吐几百 KB 会把这一轮的上下文直接塞满，
// 后面几轮模型还得反复吞这坨东西（保留头尾，中间明确标出省略了多少）
static QString clampToolResult(const QString &s, int maxChars = 60000)
{
    if (s.size() <= maxChars) return s;
    const int head = maxChars * 3 / 4;
    const int tail = maxChars - head;
    return s.left(head)
           + QStringLiteral("\n\n…（中间省略 %1 字符；需要细节请缩小范围或分段读）\n\n")
                 .arg(s.size() - maxChars)
           + s.right(tail);
}

// ════════════════════════════════════════════════════════════════
//  上下文预算估算 + 压缩
//  为什么要估算：发请求前完全不知道这轮有多大，等到服务端报「上下文超限」就只剩
//  「删最后一条重试」这一招（还会被误判成密钥问题）。这里按字符粗估 token，
//  超线就提前压。
//  精度：ASCII 约 4 字符/token，中日韩约 1.33 字符/token（≈0.75 token/字）。
//  不追求准，只要量级对、能在快撑爆前动手。
// ════════════════════════════════════════════════════════════════
static int estTextTokens(const QString &s)
{
    int ascii = 0, wide = 0;
    for (const QChar &c : s) {
        if (c.unicode() < 0x80) ++ascii; else ++wide;
    }
    return (ascii + 3) / 4 + (wide * 3 + 3) / 4;
}

static int estMsgTokens(const QJsonObject &m)
{
    int t = 4;                                   // role / 分隔符等结构开销
    const QJsonValue c = m.value(QStringLiteral("content"));
    if (c.isString()) {
        t += estTextTokens(c.toString());
    } else if (c.isArray()) {
        for (const QJsonValue &v : c.toArray()) {
            const QJsonObject p = v.toObject();
            const QString ty = p.value(QStringLiteral("type")).toString();
            if (ty == QLatin1String("text")) {
                t += estTextTokens(p.value(QStringLiteral("text")).toString());
            } else if (ty == QLatin1String("image_url")) {
                // 图片按档位给固定值（low ≈ 85，high/auto 1280 长边约 800~1500）
                const QString det = p.value(QStringLiteral("image_url")).toObject()
                                     .value(QStringLiteral("detail")).toString();
                t += (det == QLatin1String("low")) ? 85 : 1000;
            }
        }
    }
    if (m.contains(QStringLiteral("tool_calls"))) {
        t += estTextTokens(QString::fromUtf8(
            QJsonDocument(m.value(QStringLiteral("tool_calls")).toArray())
                .toJson(QJsonDocument::Compact)));
    }
    return t;
}

// 当前上下文总估算：messages 逐条 + 保证算上系统提示词。
// 会话一般第一条就是 role=system；但老会话里 system.content 可能被清成空串，
// 或者一条消息都还没有（新对话）——这时按即将发送的 buildSystemPrompt() 补一份，
// 否则状态栏的「上下文」会少算整段系统提示词。
static qint64 estContextTokens(const QJsonArray &msgs, const QString &sysPrompt)
{
    qint64 t = 0;
    bool hasSys = false;
    for (const QJsonValue &v : msgs) {
        const QJsonObject m = v.toObject();
        t += estMsgTokens(m);
        if (m.value(QStringLiteral("role")).toString() == QLatin1String("system")) {
            const QJsonValue c = m.value(QStringLiteral("content"));
            const bool nonEmpty = c.isString() ? !c.toString().trimmed().isEmpty()
                                               : c.isArray() && !c.toArray().isEmpty();
            if (nonEmpty) hasSys = true;
        }
    }
    if (!hasSys && !sysPrompt.isEmpty())
        t += estTextTokens(sysPrompt) + 4;
    return t;
}

// 把 msgs 压到 targetTokens 以内，返回清理掉的条数。
// 原则（用户明确）：
//   ① **清工具调用**：较早的工具轮（assistant 的 tool_calls + 紧跟的 tool 返回）整组清掉；
//      assistant 若同时带了正文，剥掉 tool_calls 只留正文（对话本身不丢）。
//   ② **用户和 AI 的正文保留**：正文消息最多留最近 128 条，更早的正文才删。
//   ③ 最近 keepRecent 条（正在用的工具轮）原样不动，否则本轮工具结果会当场消失。
//   ④ 清完工具、正文压到 128 条后仍超预算也不再多删 —— 宁可略超，也不丢对话。
// 结构安全：tool 消息**绝不**与它的 assistant 分离，否则网关直接 400。
// 保护区：第一条 system、最后 keepRecent 条、以及任何跨过保护边界的工具组。
static int compressContext(QJsonArray &msgs, qint64 targetTokens, int keepRecent)
{
    const int n = msgs.size();
    if (n <= 2) return 0;

    QVector<int> cost(n);
    qint64 total = 0;
    for (int i = 0; i < n; ++i) {
        cost[i] = estMsgTokens(msgs.at(i).toObject());
        total += cost[i];
    }
    if (total <= targetTokens) return 0;

    const bool hasSys = msgs.at(0).toObject().value(QStringLiteral("role")).toString()
                        == QLatin1String("system");
    const int protectFrom = qMax(hasSys ? 1 : 0, n - qMax(2, keepRecent));

    // ── 第一遍：清较早的整组工具调用，正文先全留 ──
    QJsonArray kept;
    int cleaned = 0;
    for (int i = 0; i < n; ) {
        const QJsonObject o = msgs.at(i).toObject();
        const QString role = o.value(QStringLiteral("role")).toString();
        if (role == QLatin1String("assistant") && o.contains(QStringLiteral("tool_calls"))) {
            int j = i + 1;
            while (j < n && msgs.at(j).toObject().value(QStringLiteral("role")).toString()
                            == QLatin1String("tool")) {
                ++j;
            }
            if (i < protectFrom && j <= protectFrom && total > targetTokens) {
                const QString content = o.value(QStringLiteral("content")).toString();
                qint64 saved = 0;
                if (!content.trimmed().isEmpty()) {
                    QJsonObject bare;
                    bare[QStringLiteral("role")] = QStringLiteral("assistant");
                    bare[QStringLiteral("content")] = content;
                    kept.append(bare);
                    saved += cost[i] - estMsgTokens(bare);
                } else {
                    saved += cost[i];
                }
                for (int k = i + 1; k < j; ++k) saved += cost[k];
                total -= saved;
                cleaned += j - i;
                i = j;
                continue;
            }
            for (int k = i; k < j; ++k) kept.append(msgs.at(k));   // 保护区内：整组保留
            i = j;
            continue;
        }
        if (role == QLatin1String("tool") && i < protectFrom && total > targetTokens) {
            total -= cost[i];                                       // 无主的 tool 消息
            ++cleaned;
            ++i;
            continue;
        }
        kept.append(msgs.at(i));
        ++i;
    }

    // ── 第二遍：正文消息只保留最近 128 条（user / assistant）──
    const int kKeepBody = 128;
    int bodyCount = 0;
    for (const QJsonValue &v : std::as_const(kept)) {
        const QString role = v.toObject().value(QStringLiteral("role")).toString();
        if (role == QLatin1String("user") || role == QLatin1String("assistant")) ++bodyCount;
    }
    if (bodyCount > kKeepBody) {
        int toDrop = bodyCount - kKeepBody;
        QJsonArray trimmed;
        for (const QJsonValue &v : std::as_const(kept)) {
            const QString role = v.toObject().value(QStringLiteral("role")).toString();
            if (toDrop > 0 && (role == QLatin1String("user") || role == QLatin1String("assistant"))) {
                --toDrop;
                ++cleaned;
                continue;
            }
            trimmed.append(v);
        }
        kept = trimmed;
    }

    if (cleaned <= 0) return 0;
    msgs = kept;
    return cleaned;
}

// ════════════════════════════════════════════════════════════════
//  loadimg 用：把本地图片**真的**送进上下文
//  工具返回值只能是一句话，图片本体必须以 user 消息里的 image_url 追加，
//  下一轮请求模型才看得见。顺手缩尺寸 / 转 JPEG，一张截图别吃掉几十万 token。
// ════════════════════════════════════════════════════════════════
static QStringList imgPathsFromArg(const QString &arg, const QString &baseDir = QString())
{
    // 工具参数是 JSON：{"p1":"![img](路径)"}，先解析再取 p1，别对着转义后的原文找路径
    QString raw = arg;
    const QJsonDocument d = QJsonDocument::fromJson(arg.toUtf8());
    if (d.isObject()) {
        const QString t = d.object().value(QStringLiteral("p1")).toString();
        if (!t.isEmpty()) raw = t;
    }

    // 绝对路径直接用；相对路径按插件目录补全（模型经常只写 assets/a.png）
    const auto resolve = [&baseDir](const QString &p0) -> QString {
        const QString p = p0.trimmed();
        if (p.isEmpty()) return QString();
        const QFileInfo fi(p);
        if (fi.exists()) return fi.absoluteFilePath();
        if (!baseDir.isEmpty()) {
            const QFileInfo f2(QDir(baseDir).filePath(p));
            if (f2.exists()) return f2.absoluteFilePath();
        }
        return QString();
    };

    QStringList out;
    const QRegularExpression re(QStringLiteral(R"(!\[[^\]]*\]\(([^)]+)\))"));
    auto it = re.globalMatch(raw);
    while (it.hasNext()) {
        const QString p = resolve(it.next().captured(1));
        if (!p.isEmpty() && !out.contains(p)) out.append(p);
    }
    if (out.isEmpty()) {                       // 也允许直接给路径，多行/逗号/分号分隔
        const QStringList parts = raw.split(QRegularExpression(QStringLiteral("[\\r\\n,;]")),
                                            Qt::SkipEmptyParts);
        for (const QString &p0 : parts) {
            const QString p = resolve(p0);
            if (!p.isEmpty() && !out.contains(p)) out.append(p);
        }
    }
    return out;
}

// ① 解码 + 压缩 + 编码：默认长边 1280，有 alpha 走 PNG，其余走 JPEG q88（截图/照片体积差一个量级）
//    maxSide 由 detail 决定：low 走 512（对应 OpenAI 的 low 档，token 固定 ~85），其余 1280。
static bool imgPrepBytes(const QString &path, QByteArray *raw, QString *mime, QString *info, int maxSide = 1280)
{
    const QFileInfo fi(path);
    if (!fi.exists() || fi.size() > 12 * 1024 * 1024) return false;   // 太大别塞
    QImage img(path);
    if (img.isNull()) return false;

    const QSize orig = img.size();
    if (qMax(orig.width(), orig.height()) > maxSide)
        img = img.scaled(maxSide, maxSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);

    QByteArray buf;
    QBuffer qb(&buf);
    qb.open(QIODevice::WriteOnly);
    QString m = QStringLiteral("image/png");
    if (img.hasAlphaChannel()) {
        img.save(&qb, "PNG");
    } else {
        m = QStringLiteral("image/jpeg");
        img.save(&qb, "JPEG", 88);
    }
    qb.close();
    if (buf.isEmpty()) return false;

    if (raw)  *raw = buf;
    if (mime) *mime = m;
    if (info) *info = QStringLiteral("%1 %2x%3").arg(fi.fileName())
                          .arg(orig.width()).arg(orig.height());
    return true;
}

// 从上传接口响应里抠出一个 http(s) URL。
// 内置草料是 {"status":"1","data":{"path":"..."}}；自定义接口常见 {"url":..} / {"data":{"url":..}}，
// 也有直接回一行纯文本 URL 的。全都认，认不出就返回空 → 回落 data URI。
static QString pickCdnUrl(const QString &resp)
{
    const QString t = resp.trimmed();
    const QJsonObject o = QJsonDocument::fromJson(t.toUtf8()).object();
    if (!o.isEmpty()) {
        const QJsonObject d = o.value(QStringLiteral("data")).toObject();
        const QStringList cand{
            d.value(QStringLiteral("path")).toString(),
            d.value(QStringLiteral("url")).toString(),
            o.value(QStringLiteral("url")).toString(),
            o.value(QStringLiteral("path")).toString(),
        };
        for (const QString &s : cand)
            if (s.startsWith(QLatin1String("http"), Qt::CaseInsensitive)) return s;
        return QString();
    }
    if (t.startsWith(QLatin1String("http"), Qt::CaseInsensitive) && !t.contains(QLatin1Char('\n')))
        return t;
    return QString();
}

// ② 图床上传（默认 cli.im —— 实测它落在阿里云 OSS 杭州的公共只读桶 public-cli，永久有效）。
// 为什么：一条 data URI 是 150–400KB，8 张就能把请求体撑到 2–3MB；换成 https URL 后整轮只剩几十字节。
// ⚠ token 一点也不省 —— 模型照样按像素块算，所以上下文总量还得卡（见 removeimg 的窗口）。
// ⚠ 同步阻塞：NetManager 自带 m_netThread，future.get() 不等调用方的事件循环，
//   但调用线程会停在网络往返上（本项目 web_fetch 等工具也是这么调的）。
//   所以：超时压到 12s、连续失败就熔断，别为一张图把界面钉住几分钟。
static QString cdnUploadSync(const QByteArray &raw, const QString &mime, QString *err)
{
    if (raw.isEmpty()) { if (err) *err = QStringLiteral("empty bytes"); return QString(); }

    // 同一张图反复 loadimg（画完自己再看一遍）不重复上传：按压缩后的字节算 key
    const QString key = QString::fromLatin1(
        QCryptographicHash::hash(raw, QCryptographicHash::Md5).toHex());
    static QHash<QString, QString> cache;
    static QMutex cacheLock;
    {
        QMutexLocker lk(&cacheLock);
        auto it = cache.constFind(key);
        if (it != cache.constEnd()) return it.value();
    }

    // 熔断：图床挂了 / 被墙了就整轮整轮地等超时，三次之后这一小时内不再试
    static QMutex failLock;
    static int failCount = 0;
    static qint64 failAt = 0;
    {
        QMutexLocker lk(&failLock);
        if (failCount >= 2 && (QDateTime::currentMSecsSinceEpoch() - failAt) < 3600LL * 1000)
            { if (err) *err = QStringLiteral("cdn disabled after 3 failures"); return QString(); }
        if (failCount >= 2) failCount = 0;   // 过了一小时，重新给机会
    }

    const QString ext = mime.contains(QLatin1String("png")) ? QStringLiteral(".png")
                                                           : QStringLiteral(".jpg");
    const QString boundary = QStringLiteral("----WebKitFormBoundary")
                             + QUuid::createUuid().toString(QUuid::WithoutBraces).left(16);
    QByteArray body;
    body.append("--" + boundary.toUtf8() + "\r\n");
    body.append("Content-Disposition: form-data; name=\"Filedata\"; filename=\""
                + key.toUtf8() + ext.toUtf8() + "\"\r\n");
    body.append("Content-Type: " + mime.toUtf8() + "\r\n\r\n");
    body.append(raw);
    body.append("\r\n--" + boundary.toUtf8() + "--\r\n");

    QHash<QString, QString> h;
    h["User-Agent"] = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36";
    h["Accept"] = "*/*";
    h["Origin"] = "https://cli.im";
    h["Referer"] = "https://cli.im/deqr/";
    h["Sec-Fetch-Site"] = "same-site";
    h["Sec-Fetch-Mode"] = "cors";
    h["Content-Type"] = "multipart/form-data; boundary=" + boundary;

    // 上传地址可换成自己的：g_config["ai_img_cdn_url"] 留空就走内置（草料）。
    // 想换成自己的 OSS/COS/自建图床时填进去，响应里带 URL 就能认（见 pickCdnUrl）。
    const QString custom = g_config.value(QStringLiteral("ai_img_cdn_url")).toString().trimmed();
    const QString upUrl = custom.isEmpty()
        ? QStringLiteral("https://upload.api.cli.im/upload.php?kid=cliim")
        : custom;

    QString resp;
    bool ok = true;
    try {
        resp = NetManager::instance()->post(upUrl, body, h, 8000).get();
    } catch (...) {
        ok = false;
    }
    if (!ok || resp.isEmpty()) {
        QMutexLocker lk(&failLock);
        ++failCount; failAt = QDateTime::currentMSecsSinceEpoch();
        if (err) *err = QStringLiteral("network/timeout");
        return QString();
    }

    // 解析：内置草料给 {status,data:{path}}；自定义接口容忍 {url}/{data:{url}}/纯文本
    QString url = pickCdnUrl(resp);
    if (url.isEmpty()) {
        QMutexLocker lk(&failLock);
        ++failCount; failAt = QDateTime::currentMSecsSinceEpoch();
        if (err) *err = QStringLiteral("no url in response: ") + resp.left(120);
        return QString();
    }

    // ⚠ 草料返回的是 http://oss-cn-hangzhou.aliyuncs.com/public-cli/free/xxx.png —— **明文 http**。
    // 不少网关只收 https（或把 http 图片当不安全直接拒），而同一个 path-style 地址换成 https
    // 实测一样 200，所以这里统一升级。这就是「图床明明没炸、图却拉不下来」最常见的原因。
    if (url.startsWith(QLatin1String("http://"), Qt::CaseInsensitive))
        url = QStringLiteral("https://") + url.mid(7);

    {
        QMutexLocker lk(&failLock);  failCount = 0;
        QMutexLocker lk2(&cacheLock); cache.insert(key, url);
    }
    return url;
}

// ③ 进上下文用的 uri：优先图床 URL（请求体小一个数量级），失败/关掉就回落 data URI
//    detail: "low" 长边压到 512（OpenAI low 档，token 固定 ~85）；"high"/"auto"/空 → 1280。
static QString imgToRefUri(const QString &path, QString *info, bool *usedCdn,
                           const QString &detail = QString())
{
    QByteArray raw; QString mime;
    const int maxSide = (detail.compare(QLatin1String("low"), Qt::CaseInsensitive) == 0) ? 512 : 1280;
    if (!imgPrepBytes(path, &raw, &mime, info, maxSide)) return QString();

    // 开关 ai_img_cdn（默认开）。关掉 = 行为完全回到改动前。
    // 图片一律走图床（2026-12-15 用户要求：base64 兜底不要了，备用图床另行配置）。
    // 传不上去就返回空串，由调用方提示「图片没进上下文」—— 绝不把几 MB base64 塞进请求/会话文件。
    if (g_config.value(QStringLiteral("ai_img_cdn")).toBool(true)) {
        QString err;
        const QString url = cdnUploadSync(raw, mime, &err);
        if (!url.isEmpty()) { if (usedCdn) *usedCdn = true; return url; }
    }
    if (usedCdn) *usedCdn = false;
    if (info) *info = QStringLiteral("（图床上传失败）");
    return QString();
}

// ════════════════════════════════════════════════════════════════
//  网页抓取（工具用）：HTML → markdown 风格文本
//  · 保留标题层级、列表、链接（相对地址补成绝对）
//  · 去掉 script / style / 注释 / svg / iframe
//  · 单页截断；可选关键词，只留命中的那几段
//  注意：没用 QTextDocumentFragment::fromHtml —— 它会把 <a href> 压成纯文字，
//  链接一丢，模型看到「详见文档」却不知道在哪，只能再搜一遍。
// ════════════════════════════════════════════════════════════════

static QString decodeHtmlEntities(const QString &s)
{
    QString r = s;
    r.replace(QStringLiteral("&nbsp;"), QStringLiteral(" "));
    r.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
    r.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
    r.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    r.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
    r.replace(QStringLiteral("&apos;"), QStringLiteral("'"));
    r.replace(QStringLiteral("&mdash;"), QStringLiteral("—"));
    r.replace(QStringLiteral("&ndash;"), QStringLiteral("–"));
    r.replace(QStringLiteral("&hellip;"), QStringLiteral("…"));
    r.replace(QStringLiteral("&middot;"), QStringLiteral("·"));

    // 数字实体 &#123; / &#x1F600;
    const QRegularExpression re(QStringLiteral("&#(x?)([0-9a-fA-F]{1,6});"));
    QString out;
    int pos = 0;
    auto it = re.globalMatch(r);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += r.mid(pos, m.capturedStart() - pos);
        bool ok = false;
        const uint code = m.captured(2).toUInt(&ok, m.captured(1).isEmpty() ? 10 : 16);
        if (ok && code > 0 && code <= 0x10FFFF)
            out += QString::fromUcs4(&code, 1);
        pos = m.capturedEnd();
    }
    out += r.mid(pos);
    r = out;

    r.replace(QStringLiteral("&amp;"), QStringLiteral("&"));   // 必须最后解，否则 &amp;lt; 会被二次解码
    return r;
}

// 按 <meta charset> 猜编码：GBK 站（政府/老论坛）直接按 UTF-8 解会是满屏乱码
static QString decodeBodyBytes(const QByteArray &bytes)
{
    if (bytes.isEmpty()) return QString();
    if (bytes.startsWith(QByteArray::fromHex("EFBBBF"))) return QString::fromUtf8(bytes.mid(3));

    const QByteArray head = bytes.left(4096).toLower();
    const bool maybeGbk = head.contains("charset=gb") || head.contains("charset=\"gb")
                       || head.contains("charset=big5") || head.contains("charset=\"big5");

#if QT_VERSION < QT_VERSION_CHECK(6,0,0)
    if (maybeGbk) {
        if (QTextCodec *codec = QTextCodec::codecForName("GB18030")) {
            const QString s = codec->toUnicode(bytes);
            if (!s.contains(QChar(0xFFFD))) return s;
        }
    }
#else
    Q_UNUSED(maybeGbk)
#endif
    return QString::fromUtf8(bytes);
}

// ── GUI 线程「等后台结果」的统一写法 ──
// 本文件里所有「必须等一个结果才继续」的工具（读网页、下载图片、跑命令、画图）都在
// GUI 线程执行，直接 future.get() / waitForFinished() 会让窗口 5 秒后就「未响应」。
// 正确做法：请求丢后台线程，当前线程 for 循环「转事件 → 查完成 → 睡 4ms」（约 16ms 一帧）。
// 取消/超时的 future 丢进孤儿列表：.share() 的 shared_future 析构不阻塞，
// 换成普通 std::async future 会在析构里 join，等于又卡回去了。
static QVector<std::shared_future<QByteArray>> &orphanFutures()
{
    static QVector<std::shared_future<QByteArray>> v;
    return v;
}

static QByteArray waitFutureUi(std::shared_future<QByteArray> fut, int timeoutMs,
                               const std::function<bool()> &cancel = std::function<bool()>())
{
    QElapsedTimer tick;
    tick.start();
    const qint64 hardStop = qint64(timeoutMs) + 5000;

    for (;;) {
        if (fut.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            return fut.get();
        if (cancel && cancel()) break;
        if (tick.elapsed() > hardStop) break;

        QCoreApplication::processEvents(QEventLoop::AllEvents, 12);
        QThread::msleep(4);
    }

    orphanFutures().push_back(fut);                      // 不等了，让它自己跑完
    QVector<std::shared_future<QByteArray>> &v = orphanFutures();
    for (int i = v.size() - 2; i >= 0; --i)              // 顺手清掉已经完成的
        if (v[i].wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            v.remove(i);
    return QByteArray();
}

// 注意：这里以前有个 waitProcessUi()（processEvents + msleep 轮询等 QProcess），
// 已删除 —— exec_cmd 跑在 AI 的后台线程，processEvents 在那儿是空操作，
// 反而会让「命令早跑完了」也要干等到超时。后台线程只能用 QProcess 自带的
// waitForStarted / waitForReadyRead / waitForFinished（内部等待，不依赖事件循环）。

// 压缩成一行再截断 —— 错误/返回内容要进上下文，一整页 HTML 塞进去既没用又费 token。
static QString drawErrBrief(const QString &s, int max = 256)
{
    QString t = s.simplified();
    if (t.size() > max) t = t.left(max) + QStringLiteral("…");
    return t;
}

// GUI 线程等一个 RawReply（转事件循环 + 超时）。超时时把 future 丢掉即可 ——
// shared_future 的析构不阻塞，后台线程跑完自己回收（换成普通 future 会 join 回去）。
static RawReply waitRawUi(std::shared_future<RawReply> fut, int timeoutMs)
{
    RawReply r;
    QElapsedTimer tick;
    tick.start();
    const qint64 hardStop = qint64(timeoutMs) + 5000;
    for (;;) {
        if (fut.wait_for(std::chrono::seconds(0)) == std::future_status::ready) return fut.get();
        if (tick.elapsed() > hardStop) break;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 12);
        QThread::msleep(4);
    }
    r.timedOut = true;
    r.errorString = QStringLiteral("等了 %1 秒没结果").arg(qMax(1, timeoutMs / 1000));
    return r;
}

// 一批请求一起等（多连接分段下载用）。和 waitRawUi 一样在 GUI 线程转事件循环，
// 区别是**同时**等所有 future：一条一条等就把并发又等成串行了。
static QVector<RawReply> waitRawSet(const QVector<std::shared_future<RawReply>> &futs, int hardMs)
{
    QVector<RawReply> out(futs.size());
    QVector<bool> done(futs.size(), false);
    QElapsedTimer tick;
    tick.start();
    int remain = futs.size();
    while (remain > 0 && tick.elapsed() <= hardMs) {
        for (int i = 0; i < futs.size(); ++i) {
            if (done.at(i)) continue;
            if (futs.at(i).wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                out[i] = futs.at(i).get();
                done[i] = true;
                --remain;
            }
        }
        if (remain <= 0) break;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 12);
        QThread::msleep(4);
    }
    for (int i = 0; i < futs.size(); ++i) {
        if (done.at(i)) continue;
        out[i].timedOut = true;
        out[i].errorString = QStringLiteral("等了 %1 秒没结果").arg(qMax(1, hardMs / 1000));
    }
    return out;
}

// 把 RawReply 的空 body 翻译成一句能定位问题的话：状态码 / Qt 错误 / 最终地址
static QString rawReplyBrief(const RawReply &r, const QString &askedUrl)
{
    if (r.timedOut) return r.errorString;
    QString why = r.httpStatus > 0
                      ? QStringLiteral("HTTP %1").arg(r.httpStatus)
                      : QStringLiteral("没收到响应（连接没建起来 / 被拒绝 / 被拦）");
    if (!r.errorString.isEmpty()) why += QStringLiteral("，") + r.errorString;
    // 收到一半被打断：说清「收了多少」——不然「HTTP 200 + Operation canceled」看着像防盗链，
    // 实际往往只是慢 / 被我们自己掐了。
    if (r.bytesReceived > 0) {
        // 206 的 Content-Length 只是本段长度，别写成「已收 551 / 538 KB」这种鬼话
        const QString got = (r.contentLength > 0 && r.httpStatus != 206)
                                ? QStringLiteral("%1 / %2 KB").arg(r.bytesReceived / 1024)
                                      .arg(r.contentLength / 1024)
                                : QStringLiteral("%1 KB").arg(r.bytesReceived / 1024);
        why += QStringLiteral("（已收 %1%2）").arg(got,
                    r.aborted ? QStringLiteral("，传输被中断") : QString());
    }
    if (!r.finalUrl.isEmpty() && r.finalUrl != askedUrl)
        why += QStringLiteral("，最终地址 %1").arg(drawErrBrief(r.finalUrl, 120));
    return why;
}

// 带元信息的网页请求：老调用方（fetchRawBody）照旧只拿 body；
// llwye 用 fetchRawReply 拿状态码 / Content-Type / 重定向 / 耗时 / ETag。
static RawReply fetchRawReply(const QString &urlIn, QString &err, int timeoutMs = 25000,
                              const QHash<QString, QString> &extraHeaders = QHash<QString, QString>())
{
    RawReply r;
    QString url = urlIn.trimmed();
    if (url.isEmpty()) { err = QStringLiteral("链接不能为空"); return r; }
    if (!url.contains(QStringLiteral("://"))) url.prepend(QStringLiteral("https://"));

    const QUrl u(url);
    if (!u.isValid() || u.host().isEmpty()) {
        err = QStringLiteral("链接不合法：%1").arg(urlIn);
        return r;
    }

    QHash<QString, QString> headers;
    headers.insert(QStringLiteral("Accept"),
                   QStringLiteral("text/html,application/xhtml+xml,application/xml;q=0.9,application/json;q=0.9,*/*;q=0.8"));
    headers.insert(QStringLiteral("Accept-Language"), QStringLiteral("zh-CN,zh;q=0.9,en;q=0.8"));
    for (auto it = extraHeaders.constBegin(); it != extraHeaders.constEnd(); ++it)
        headers.insert(it.key(), it.value());

    // 请求走后台线程，GUI 线程转事件循环等 —— 直接 .get() 会把窗口卡到「未响应」
    const QString urlStr = u.toString();
    r = waitRawUi(
        std::async(std::launch::async, [urlStr, headers, timeoutMs]() -> RawReply {
            try { return NetManager::instance()->getRaw(urlStr, headers, timeoutMs).get(); }
            catch (...) {
                RawReply e;
                e.errorString = QStringLiteral("请求抛出异常");
                return e;
            }
        }).share(), timeoutMs + 3000);

    // 以前只有一句「没拿到内容：可能超时、域名不通、被 WAF 拦了…」——
    // 那等于把四种原因糊在一起，用户没法判断。现在带状态码和 Qt 的错误描述。
    if (r.body.isEmpty())
        err = QStringLiteral("没拿到内容：") + rawReplyBrief(r, urlStr);
    return r;
}

static QByteArray fetchRawBody(const QString &urlIn, QString &err, int timeoutMs = 25000)
{
    return fetchRawReply(urlIn, err, timeoutMs).body;
}

static QString htmlToMarkdown(const QString &rawHtml, const QString &baseUrl)
{
    QString h = rawHtml;
    const int kMaxHtml = 2 * 1024 * 1024;         // 再大的页面正则跑起来太慢
    if (h.size() > kMaxHtml) h = h.left(kMaxHtml);

    const QRegularExpression::PatternOptions CI = QRegularExpression::CaseInsensitiveOption;

    // 1. 注释 + 脚本/样式/内嵌框架整块删掉（连内容一起）
    h.remove(QRegularExpression(QStringLiteral("<!--[\\s\\S]*?-->")));
    h.remove(QRegularExpression(QStringLiteral("<(script|style|noscript|svg|iframe|template|canvas)\\b[\\s\\S]*?</\\1>"), CI));
    h.remove(QRegularExpression(QStringLiteral("<(script|style|noscript|svg|iframe|template|canvas)\\b[^>]*/?>"), CI));

    // 1.5 <pre> 原样保留成围栏代码块（返回示例 / 参数表常在这里）：
    // 先换成占位符，免得里面的缩进/换行被后面的空白压缩和标签剥离弄丢。
    QVector<QString> preBlocks;
    {
        const QRegularExpression rePre(QStringLiteral("<pre\\b[^>]*>([\\s\\S]*?)</pre>"), CI);
        QString out;
        int pos = 0;
        auto itp = rePre.globalMatch(h);
        while (itp.hasNext()) {
            const QRegularExpressionMatch pm = itp.next();
            out += h.mid(pos, pm.capturedStart() - pos);
            QString code = pm.captured(1);
            code.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
            code = decodeHtmlEntities(code);
            code.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
            code.replace(QLatin1Char('\r'), QLatin1Char('\n'));
            code.replace(QChar(0x00A0), QLatin1Char(' '));
            out += QStringLiteral("\n\nQQPREBLOCK%1QQ\n\n").arg(preBlocks.size());
            preBlocks.append(code.trimmed());
            pos = pm.capturedEnd();
        }
        out += h.mid(pos);
        h = out;
    }

    // 2. 标题（拿来做首行）
    QString title;
    const auto tm = QRegularExpression(QStringLiteral("<title[^>]*>([\\s\\S]*?)</title>"), CI).match(h);
    if (tm.hasMatch()) title = decodeHtmlEntities(tm.captured(1)).simplified();

    // 3. 链接：文字 (绝对地址)；锚点、javascript: 只留文字
    {
        const QUrl base(baseUrl);
        const QRegularExpression reLink(
            QStringLiteral("<a\\b[^>]*?href\\s*=\\s*[\"']([^\"']*)[\"'][^>]*>([\\s\\S]*?)</a>"), CI);
        QString out;
        int pos = 0;
        auto it = reLink.globalMatch(h);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            out += h.mid(pos, m.capturedStart() - pos);

            QString text = m.captured(2);
            text.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
            text = text.simplified();

            const QString href = m.captured(1).trimmed();
            if (href.isEmpty() || href.startsWith(QLatin1Char('#'))
                || href.startsWith(QStringLiteral("javascript:"), Qt::CaseInsensitive)) {
                out += text;
            } else {
                const QString abs = base.isValid() ? base.resolved(QUrl(href)).toString() : href;
                if (text.isEmpty() || text == abs) out += abs;
                else out += text + QStringLiteral(" (") + abs + QLatin1Char(')');
            }
            pos = m.capturedEnd();
        }
        out += h.mid(pos);
        h = out;
    }

    // 4. 块级标签 → 换行；列表 → "- "；标题 → "#..."
    for (int lv = 1; lv <= 6; ++lv) {
        h.replace(QRegularExpression(QStringLiteral("<h%1\\b[^>]*>").arg(lv), CI),
                  QStringLiteral("\n\n") + QString(lv, QLatin1Char('#')) + QLatin1Char(' '));
        h.replace(QRegularExpression(QStringLiteral("</h%1\\s*>").arg(lv), CI), QStringLiteral("\n\n"));
    }
    h.replace(QRegularExpression(QStringLiteral("<li\\b[^>]*>"), CI), QStringLiteral("\n- "));
    h.replace(QRegularExpression(QStringLiteral("<br\\s*/?>"), CI), QStringLiteral("\n"));
    h.replace(QRegularExpression(QStringLiteral("<td\\b[^>]*>"), CI), QStringLiteral(" | "));
    h.replace(QRegularExpression(QStringLiteral("<th\\b[^>]*>"), CI), QStringLiteral(" | "));
    h.replace(QRegularExpression(QStringLiteral(
                  "<(/?)(p|div|section|article|header|footer|nav|main|aside|tr|table|thead|tbody"
                  "|ul|ol|dl|dt|dd|blockquote|pre|figure|figcaption|form|hr)\\b[^>]*>"), CI),
              QStringLiteral("\n"));

    // 5. 剩下的标签全剥掉，解实体，压空白
    h.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
    h = decodeHtmlEntities(h);
    h.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    h.replace(QChar(0x00A0), QLatin1Char(' '));
    h.replace(QRegularExpression(QStringLiteral("[\\t\\x0B\\f]+")), QStringLiteral(" "));
    h.replace(QRegularExpression(QStringLiteral(" *\\n *")), QStringLiteral("\n"));
    h.replace(QRegularExpression(QStringLiteral(" {2,}")), QStringLiteral(" "));
    h.replace(QRegularExpression(QStringLiteral("\\n{3,}")), QStringLiteral("\n\n"));
    h = h.trimmed();

    if (!title.isEmpty() && !h.startsWith(title))
        h = QStringLiteral("# ") + title + QStringLiteral("\n\n") + h;

    // 把占位的 <pre> 代码块换回真正的 markdown fence（原文照留，不折叠空白）
    for (int i = 0; i < preBlocks.size(); ++i) {
        const QString fence = QStringLiteral("```\n") + preBlocks.at(i) + QStringLiteral("\n```");
        h.replace(QStringLiteral("QQPREBLOCK%1QQ").arg(i), fence);
    }
    return h;
}

// 只留「命中搜索词的那一行 + 它下面几行」当上下文，中间用 … 表示跳过。
// 以前是前 1 行 + 后 2 行 → 命中行下面只跟一行「### 新增」就断了，正文全被省略（用户反馈看不到内容）。
// 现在按非空行数往下数，空行照留（保住 markdown 段落），后面还能接上内容。
static QString keywordSnippets(const QString &text, const QString &kw, int maxChars)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    QVector<char> keep(lines.size(), 0);

    const int kAfter = 5;                    // 命中行下面带几行非空内容
    int hits = 0;
    for (int i = 0; i < lines.size(); ++i) {
        if (!lines.at(i).contains(kw, Qt::CaseInsensitive)) continue;
        ++hits;
        keep[i] = 1;
        int got = 0;
        for (int k = i + 1; k < lines.size() && got < kAfter; ++k) {
            keep[k] = 1;
            if (!lines.at(k).trimmed().isEmpty()) ++got;
        }
    }

    if (hits == 0)
        return QString();                 // 没命中交给调用方给提示，别在这里拼半张话

    QStringList out;
    int chars = 0;
    bool gap = false;
    for (int i = 0; i < lines.size(); ++i) {
        if (!keep.at(i)) { gap = !out.isEmpty(); continue; }
        if (gap) { out << QStringLiteral("…"); gap = false; }
        out << lines.at(i);
        chars += lines.at(i).size() + 1;
        if (chars >= maxChars) { out << QStringLiteral("…（还有更多命中，先看这些）"); break; }
    }
    return out.join(QLatin1Char('\n'));
}

// ════════════════════════════════════════════════════════════════
//  llwye 增强支撑：缓存差异 + 元信息 + 软 404/SPA 检测 + 迷你 HTML 树
//  （选器提取 / 列表成表 / 链接清单 / 站点链接发现）
// ════════════════════════════════════════════════════════════════

struct WebCacheEntry {
    QString finalUrl;
    QString etag;
    QString lastModified;
    QString contentType;
    QString rawHtml;      // 解码后的原文（HTML / JSON）
    QString markdown;     // 转好的 markdown（JSON 时是原文）
    QByteArray rawMd5;    // 原文指纹：没 ETag 也能判「这次内容和上次一样」
    QByteArray head;      // 原始响应体前 512 字节（魔数兜底判定用，304 时沿用）
    qint64 savedAtMs = 0;
    int status = 0;
    qint64 bytes = 0;
};

static QHash<QString, WebCacheEntry> &webCacheStore()
{
    static QHash<QString, WebCacheEntry> m;
    return m;
}

struct WebPage {
    QString askedUrl;
    QString finalUrl;
    int status = 0;
    QString contentType;
    QString mime;
    QString contentEncoding;
    qint64 bytes = 0;
    qint64 elapsedMs = 0;
    int redirects = 0;
    QString etag;
    QString lastModified;
    QString html;           // 解码后的原文
    QString markdown;       // markdown（html 才转；json 是原文）
    bool isJson = false;
    bool fromCache = false;
    bool notModified = false;
    bool unchanged = false;
    bool hasPrev = false;
    qint64 cachedAtMs = 0;      // 「内容未变」时上次缓存的时间（提示里告诉用户上次什么时候读的）
    QString prevMarkdown;
    QByteArray head;            // 原始响应体前 512 字节（Content-Type 撒谎时按魔数识别）
    QString error;
};

static QString webMimeOf(const QString &contentType)
{
    return contentType.section(QLatin1Char(';'), 0, 0).trimmed().toLower();
}

static QString webNormUrl(const QString &raw)
{
    QString u = raw.trimmed();
    if (u.isEmpty()) return u;
    if (!u.contains(QStringLiteral("://"))) u.prepend(QStringLiteral("https://"));
    QUrl q(u);
    if (!q.isValid()) return u;
    q.setFragment(QString());
    return q.toString();
}

static QString webOriginOf(const QString &url)
{
    const QUrl u(url);
    if (!u.isValid() || u.host().isEmpty()) return QString();
    QUrl o;
    o.setScheme(u.scheme());
    o.setHost(u.host());
    if (u.port() > 0) o.setPort(u.port());
    return o.toString(QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment);
}

static QString webMetaLine(const WebPage &p)
{
    const QString st = p.status > 0 ? QString::number(p.status) : QStringLiteral("无响应");
    const QString type = p.mime.isEmpty() ? QStringLiteral("未知类型")
                                          : p.contentType.section(QLatin1Char(';'), 0, 0).trimmed();
    QString line = QStringLiteral("fetch: %1 → %2 %3 · %4B")
                       .arg(p.askedUrl, st, type,
                            QLocale(QLocale::English).toString(static_cast<qlonglong>(p.bytes)));
    if (!p.contentEncoding.isEmpty()
        && p.contentEncoding.compare(QStringLiteral("identity"), Qt::CaseInsensitive) != 0)
        line += QStringLiteral(" · %1").arg(p.contentEncoding.toLower());
    if (p.redirects > 0 && !p.finalUrl.isEmpty())
        line += QStringLiteral(" · 重定向 %1 次 → %2").arg(p.redirects).arg(p.finalUrl);
    else
        line += QStringLiteral(" · 无重定向");
    line += QStringLiteral(" · %1s").arg(QString::number(p.elapsedMs / 1000.0, 'f', 2));
    if (p.notModified || p.unchanged) {
        const QString when = p.cachedAtMs > 0
            ? QDateTime::fromMSecsSinceEpoch(p.cachedAtMs).toString(QStringLiteral("MM-dd HH:mm"))
            : QString();
        line += p.notModified ? QStringLiteral(" · 304 未变化") : QStringLiteral(" · 内容未变");
        if (!when.isEmpty()) line += QStringLiteral("（上次 %1）").arg(when);
    } else if (p.fromCache) line += QStringLiteral(" · 命中缓存");
    return line;
}

static bool webSameSiteHost(const QString &hostA, const QString &hostB)
{
    if (hostA.isEmpty() || hostB.isEmpty()) return false;
    const QString a = hostA.toLower(), b = hostB.toLower();
    if (a == b) return true;
    const QStringList sa = a.split(QLatin1Char('.')), sb = b.split(QLatin1Char('.'));
    if (sa.size() >= 2 && sb.size() >= 2)
        return sa.mid(sa.size() - 2) == sb.mid(sb.size() - 2);
    return false;
}

// 取网页（带缓存 / 条件请求 / 元信息）。force=true 跳过 304/未变化判断直接拿全文。
static WebPage fetchWebPage(const QString &urlIn, bool force, bool useCache = true, int timeoutMs = 25000)
{
    WebPage p;
    p.askedUrl = urlIn.trimmed();
    const QString url = webNormUrl(p.askedUrl);
    if (url.isEmpty()) { p.error = QStringLiteral("链接不能为空"); return p; }
    const QUrl q(url);
    if (!q.isValid() || q.host().isEmpty()) {
        p.error = QStringLiteral("链接不合法：%1").arg(urlIn);
        return p;
    }
    p.askedUrl = q.toString();

    const QString key = p.askedUrl;
    WebCacheEntry oldCopy;
    bool hasOld = false;
    if (useCache && webCacheStore().contains(key)) {
        oldCopy = webCacheStore().value(key);
        hasOld = !oldCopy.markdown.isEmpty();
    }

    QHash<QString, QString> hdr;
    if (hasOld && !force) {
        if (!oldCopy.etag.isEmpty()) hdr.insert(QStringLiteral("If-None-Match"), oldCopy.etag);
        if (!oldCopy.lastModified.isEmpty()) hdr.insert(QStringLiteral("If-Modified-Since"), oldCopy.lastModified);
    }

    QString err;
    const RawReply r = fetchRawReply(url, err, timeoutMs, hdr);
    p.status = r.httpStatus;
    p.contentType = r.contentType;
    p.mime = webMimeOf(r.contentType);
    p.contentEncoding = r.contentEncoding;
    p.elapsedMs = r.elapsedMs;
    p.redirects = r.redirects;
    p.etag = r.etag;
    p.lastModified = r.lastModified;
    p.finalUrl = r.finalUrl.isEmpty() ? url : r.finalUrl;
    p.bytes = r.body.size();
    p.head = r.body.left(512);

    if (r.body.isEmpty()) {
        if (hasOld && r.httpStatus == 304) {
            p.status = 304;
            p.notModified = true;
            p.fromCache = true;
            p.cachedAtMs = oldCopy.savedAtMs;
            p.html = oldCopy.rawHtml;
            p.markdown = oldCopy.markdown;
            p.mime = oldCopy.contentType.isEmpty() ? p.mime : webMimeOf(oldCopy.contentType);
            p.finalUrl = oldCopy.finalUrl.isEmpty() ? p.finalUrl : oldCopy.finalUrl;
            p.bytes = oldCopy.bytes;
            p.head = oldCopy.head;
            return p;
        }
        p.error = err.isEmpty() ? QStringLiteral("响应为空") : err;
        return p;
    }

    const QString decoded = decodeBodyBytes(r.body);
    p.html = decoded;
    const QString lowHead = decoded.left(200).trimmed();
    const bool maybeJson = p.mime.contains(QStringLiteral("json"))
                           || lowHead.startsWith(QLatin1Char('{'))
                           || lowHead.startsWith(QLatin1Char('['));
    if (maybeJson) {
        QJsonParseError pe;
        QJsonDocument::fromJson(decoded.trimmed().toUtf8(), &pe);
        p.isJson = (pe.error == QJsonParseError::NoError)
                   || p.mime.contains(QStringLiteral("json"));
    }

    const bool looksHtml = p.mime.contains(QStringLiteral("html")) || p.mime.contains(QStringLiteral("xml"))
                           || decoded.left(600).contains(QStringLiteral("<html"), Qt::CaseInsensitive)
                           || decoded.left(600).contains(QStringLiteral("<body"), Qt::CaseInsensitive);
    if (p.isJson)
        p.markdown = decoded.trimmed();
    else if (looksHtml)
        p.markdown = htmlToMarkdown(decoded, p.finalUrl);
    else
        p.markdown = decoded.trimmed();

    if (useCache && p.status == 200) {
        const QByteArray md5 = QCryptographicHash::hash(r.body, QCryptographicHash::Md5);
        WebCacheEntry e;
        e.finalUrl = p.finalUrl;
        e.etag = p.etag;
        e.lastModified = p.lastModified;
        e.contentType = p.contentType;
        e.rawHtml = p.html;
        e.markdown = p.markdown;
        e.rawMd5 = md5;
        e.head = p.head;
        e.savedAtMs = QDateTime::currentMSecsSinceEpoch();
        e.status = p.status;
        e.bytes = p.bytes;
        if (!force && hasOld) {
            if (!oldCopy.rawMd5.isEmpty() && oldCopy.rawMd5 == md5) {
                p.unchanged = true;
                p.fromCache = true;
                p.cachedAtMs = oldCopy.savedAtMs;
                if (e.etag.isEmpty()) e.etag = oldCopy.etag;
                if (e.lastModified.isEmpty()) e.lastModified = oldCopy.lastModified;
                e.rawHtml = oldCopy.rawHtml;
                e.markdown = oldCopy.markdown;
                p.markdown = oldCopy.markdown;
                p.html = oldCopy.rawHtml;
            } else {
                p.hasPrev = true;
                p.prevMarkdown = oldCopy.markdown;
            }
        }
        if (webCacheStore().size() > 64) webCacheStore().clear();   // 别无限囤大页面
        webCacheStore().insert(key, e);
    }
    return p;
}

static QString webStripTagsBrief(const QString &html)
{
    QString t = html;
    t.remove(QRegularExpression(QStringLiteral("<(script|style|noscript)[\\s\\S]*?</\\1>"),
                                QRegularExpression::CaseInsensitiveOption));
    t.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
    return decodeHtmlEntities(t).simplified();
}

// 404 兜底页文案特征：标题/短文命中这些词，多半是「服务端对所有未知路径都回 200 + 404 页」
static QString web404KeywordHit(const QString &text)
{
    static const QRegularExpression re(
        QStringLiteral("(?:^|[^0-9])404(?:[^0-9]|$)|页面走丢|页面不存在|页面未找到|找不到(?:该|这个|您要的)?页面|"
                       "not\\s*found|访问的页面|内容不存在|页面出错"),
        QRegularExpression::CaseInsensitiveOption);
    const auto m = re.match(text);
    return m.hasMatch() ? m.captured(0).trimmed() : QString();
}

static QString webHtmlTitle(const QString &html)
{
    const auto m = QRegularExpression(QStringLiteral("<title\\b[^>]*>([\\s\\S]*?)</title>"),
                                      QRegularExpression::CaseInsensitiveOption).match(html);
    if (!m.hasMatch()) return QString();
    return decodeHtmlEntities(m.captured(1)).simplified();
}

// 形似「404 / 页面走丢了 / 页面不存在」的兜底页？是就返回命中词（标题为教程类文章时不算）
static QString webFallback404Hit(const WebPage &p, const QString &plain)
{
    const QString title = webHtmlTitle(p.html);
    static const QRegularExpression howto(QStringLiteral("如何|怎么|怎样|处理|解决|排查|教程|指南|修复|原因|排查|示例|案例"));
    const bool titleIsGuide = howto.match(title).hasMatch();
    const QString sample = (titleIsGuide ? QString() : title) + QLatin1Char('\n') + plain.left(1200);
    return web404KeywordHit(sample);
}

// SPA / 空壳警告：HTML 很大但正文极少的典型「id=app + 一堆 script」
static QString webSpaWarning(const WebPage &p)
{
    if (p.isJson || p.html.isEmpty()) return QString();
    const bool looksHtml = p.mime.contains(QStringLiteral("html"))
                           || p.html.left(600).contains(QStringLiteral("<html"), Qt::CaseInsensitive);
    if (!looksHtml) return QString();
    const QString plain = webStripTagsBrief(p.html);
    if (plain.size() >= 300) return QString();
    if (p.html.size() < 1500) return QString();
    // 短文命中 404 文案（标题就是「404 / 页面走丢了」）：那是兜底错误页，不是 SPA，别劝人去猜 JSON 接口
    if (!webFallback404Hit(p, plain).isEmpty()) return QString();
    const bool hasJs = p.html.contains(QStringLiteral("<script"), Qt::CaseInsensitive)
                       || QRegularExpression(QStringLiteral("id\\s*=\\s*[\"'](app|root|__next|__nuxt)"),
                                             QRegularExpression::CaseInsensitiveOption).match(p.html).hasMatch();
    if (!hasJs) return QString();
    return QStringLiteral("⚠ 正文只有 %1 字符（HTML 有 %2 字符）→ 可能是 SPA/纯 JS 渲染，内容靠 XHR 接口加载；"
                          "别当成没有内容，建议直接找它的 JSON 接口。")
        .arg(QLocale(QLocale::English).toString(plain.size()))
        .arg(QLocale(QLocale::English).toString(p.html.size()));
}

static QString webListHint(const WebPage &p);

// 软 404：未知路径返回 200 + 404 错误页/整页首页壳。
// 判定顺序：① 正文极短且命中 404 关键词（最准，很多站的 404 页是独立模板，跟首页不像）；
// ② 与同源首页正文相似度 > 0.8（字符二元组 Dice 系数；首页结果按源缓存 10 分钟）。
static QString webSoft404Warning(const WebPage &p)
{
    if (p.status != 200 || p.isJson || p.html.isEmpty()) return QString();
    const bool looksHtml = p.mime.contains(QStringLiteral("html"))
                           || p.html.left(600).contains(QStringLiteral("<html"), Qt::CaseInsensitive)
                           || p.html.left(600).contains(QStringLiteral("<body"), Qt::CaseInsensitive);
    if (!looksHtml) return QString();

    const QString plain = webStripTagsBrief(p.html);
    if (plain.trimmed().isEmpty() && p.markdown.trimmed().isEmpty()) return QString();

    // ① 短文 + 404 文案
    if (plain.size() < 1500) {
        const QString hit = webFallback404Hit(p, plain);
        if (!hit.isEmpty()) {
            const QString title = webHtmlTitle(p.html);
            return QStringLiteral("⚠ 软 404（服务端返回 200，但内容是 404 错误页）：正文只有 %1 字符，命中「%2」%3。"
                                  "这个路径/接口不存在，别把这里当数据，也别再去猜它的 JSON 接口。")
                .arg(plain.size()).arg(hit,
                    title.isEmpty() ? QString() : QStringLiteral("（标题：%1）").arg(title.left(60)));
        }
    }

    if (p.markdown.trimmed().size() < 40) return QString();
    const QUrl u(p.finalUrl.isEmpty() ? p.askedUrl : p.finalUrl);
    const QString path = u.path().toLower();
    // 首页自身豁免（含 /index.html 这类首页别名）
    if (path.isEmpty() || path == QLatin1String("/") || path == QLatin1String("/index.html")
        || path == QLatin1String("/index.htm") || path == QLatin1String("/home"))
        return QString();
    // 结构检测优先于相似度：本页有明显重复列表结构（≥5 个 article/tr），就是真实数据页。
    // 列表接口/列表页常常和首页渲染同一批卡片（相似度天然很高），不能因此判成兜底页。
    if (!webListHint(p).isEmpty()) return QString();
    const QString origin = webOriginOf(u.toString());
    if (origin.isEmpty()) return QString();

    const QString rootUrl = origin + QLatin1Char('/');
    // 同源首页 10 分钟内只真抓一次：软 404 对比不该每读一个深页就重抓首页
    static QHash<QString, QPair<QString, qint64>> homeCache;
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    QString b;
    auto hc = homeCache.find(origin);
    if (hc != homeCache.end() && nowMs - hc.value().second < 10 * 60 * 1000) {
        b = hc.value().first;
    } else {
        WebPage root = fetchWebPage(rootUrl, false, true, 12000);
        if (!root.error.isEmpty() || root.markdown.trimmed().size() < 80) return QString();
        b = root.markdown;
        if (homeCache.size() > 32) homeCache.clear();
        homeCache.insert(origin, qMakePair(b, nowMs));
    }
    if (b.trimmed().size() < 80) return QString();

    const QString a = p.markdown;
    auto norm = [](const QString &s) {
        QString t = s;
        t.remove(QRegularExpression(QStringLiteral("\\s+")));
        return t;
    };
    const QString na = norm(a), nb = norm(b);
    if (na.isEmpty() || nb.isEmpty()) return QString();
    bool same = (na == nb);
    double sim = same ? 1.0 : 0.0;
    if (!same) {
        // 字符二元组 Dice 相似度（中文/英文都合适，顺序敏感）
        auto bigrams = [](const QString &s) {
            QSet<quint32> set;
            const QString t = s.left(20000);
            const int n = t.size();
            if (n < 2) return set;
            set.reserve(n);
            for (int i = 0; i + 1 < n; ++i)
                set.insert((quint32(t.at(i).unicode()) << 16) | quint32(t.at(i + 1).unicode()));
            return set;
        };
        const QSet<quint32> ba = bigrams(na), bb = bigrams(nb);
        if (!ba.isEmpty() && !bb.isEmpty()) {
            const QSet<quint32> &smallSet = ba.size() <= bb.size() ? ba : bb;
            const QSet<quint32> &bigSet = ba.size() <= bb.size() ? bb : ba;
            int inter = 0;
            for (quint32 g : smallSet) if (bigSet.contains(g)) ++inter;
            sim = 2.0 * inter / (ba.size() + bb.size());
        }
        if (sim > 0.8) same = true;
    }
    if (!same) {
        // 行级兜底（整页结构几乎逐行相同）
        const QStringList la = a.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        const QStringList lb = b.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        QHash<QString, int> cnt;
        int totalB = 0;
        for (const QString &rawLine : lb) {
            const QString k = rawLine.trimmed();
            if (k.size() < 8) continue;
            cnt[k] += 1;
            ++totalB;
        }
        int hit = 0;
        for (const QString &rawLine : la) {
            const QString k = rawLine.trimmed();
            if (k.size() < 8) continue;
            auto it = cnt.find(k);
            if (it != cnt.end() && it.value() > 0) { --it.value(); ++hit; }
        }
        if (totalB >= 5 && hit * 100 >= totalB * 85) same = true;
    }
    if (!same) return QString();
    const QString simTxt = sim > 0 ? QStringLiteral("（相似度 %1%）").arg(QString::number(sim * 100.0, 'f', 0)) : QString();
    return QStringLiteral("⚠ 疑似兜底页（软 404）：本页正文与站点首页 %1 高度一致%2 —— 这个路径可能不存在，"
                          "服务端把所有未知路径都返回了首页/SPA 壳。别把这里的正文当本页数据。").arg(rootUrl, simTxt);
}

static int webCountTag(const QString &html, const QString &tag)
{
    const QRegularExpression re(QStringLiteral("<%1\\b").arg(tag),
                                QRegularExpression::CaseInsensitiveOption);
    int n = 0;
    auto it = re.globalMatch(html);
    while (it.hasNext()) { it.next(); ++n; if (n > 3000) break; }
    return n;
}

static QString webListHint(const WebPage &p)
{
    if (p.isJson || p.html.isEmpty()) return QString();
    const bool looksHtml = p.mime.contains(QStringLiteral("html"))
                           || p.html.left(600).contains(QStringLiteral("<html"), Qt::CaseInsensitive);
    if (!looksHtml) return QString();
    const int na = webCountTag(p.html, QStringLiteral("article"));
    const int nt = webCountTag(p.html, QStringLiteral("tr"));
    if (na >= 5)
        return QStringLiteral("检测到 %1 个 <article> → 加 p4=table 可自动成表，p4=links 只要链接").arg(na);
    if (nt >= 5)
        return QStringLiteral("检测到 %1 个 <tr> → 加 p4=table 可自动成表").arg(nt);
    return QString();
}

// ── 迷你 HTML 树（CSS 简单选择器 / 列表成表 / 链接清单用）──
struct WebNode {
    QString tag;
    QString id;
    QStringList classes;
    QHash<QString, QString> attrs;
    int parent = -1;
    QVector<int> children;
    QString text;
};

static const QSet<QString> &webVoidTags()
{
    static const QSet<QString> s = {
        QStringLiteral("area"), QStringLiteral("base"), QStringLiteral("br"), QStringLiteral("col"),
        QStringLiteral("embed"), QStringLiteral("hr"), QStringLiteral("img"), QStringLiteral("input"),
        QStringLiteral("link"), QStringLiteral("meta"), QStringLiteral("param"), QStringLiteral("source"),
        QStringLiteral("track"), QStringLiteral("wbr")
    };
    return s;
}

static QString webTagNameAt(const QString &h, int from, int &endPos)
{
    int i = from;
    const int n = h.size();
    while (i < n) {
        const QChar c = h.at(i);
        if (c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char(':') || c == QLatin1Char('_')) ++i;
        else break;
    }
    endPos = i;
    return h.mid(from, i - from).toLower();
}

static void parseHtmlTree(const QString &htmlIn, QVector<WebNode> &nodes)
{
    nodes.clear();
    QString h = htmlIn.left(3 * 1024 * 1024);
    const QRegularExpression::PatternOptions CI = QRegularExpression::CaseInsensitiveOption;
    h.remove(QRegularExpression(QStringLiteral("<!--[\\s\\S]*?-->")));
    h.remove(QRegularExpression(QStringLiteral("<(script|style|noscript|svg|iframe|template|canvas)\\b[\\s\\S]*?</\\1>"), CI));
    h.remove(QRegularExpression(QStringLiteral("<(script|style|noscript|svg|iframe|template|canvas)\\b[^>]*/?>"), CI));

    nodes.reserve(2048);
    QVector<int> stack;
    const int n = h.size();
    int i = 0;
    auto appendText = [&](const QString &raw) {
        if (stack.isEmpty() || raw.isEmpty()) return;
        nodes[stack.last()].text += decodeHtmlEntities(raw);
    };

    while (i < n) {
        const int lt = h.indexOf(QLatin1Char('<'), i);
        if (lt < 0) { appendText(h.mid(i)); break; }
        if (lt > i) appendText(h.mid(i, lt - i));
        const int gt = h.indexOf(QLatin1Char('>'), lt + 1);
        if (gt < 0) break;
        const QString inner = h.mid(lt + 1, gt - lt - 1);
        i = gt + 1;
        if (inner.isEmpty()) continue;
        const QChar first = inner.at(0);
        if (first == QLatin1Char('!') || first == QLatin1Char('?')) continue;

        if (first == QLatin1Char('/')) {
            int ep = 1;
            const QString t = webTagNameAt(inner, 1, ep);
            if (t.isEmpty()) continue;
            for (int k = stack.size() - 1; k >= 0; --k) {
                if (nodes.at(stack.at(k)).tag == t) { stack.resize(k); break; }
            }
            continue;
        }

        int ep = 0;
        const QString tag = webTagNameAt(inner, 0, ep);
        if (tag.isEmpty()) { appendText(QStringLiteral("<") + inner + QStringLiteral(">")); continue; }

        // 常见可选闭合标签：避免 <li> 套 <li> 把层级撑坏
        if (!stack.isEmpty()) {
            const QString top = nodes.at(stack.last()).tag;
            if ((tag == QLatin1String("li") && top == QLatin1String("li"))
                || (tag == QLatin1String("option") && top == QLatin1String("option"))
                || ((tag == QLatin1String("td") || tag == QLatin1String("th"))
                    && (top == QLatin1String("td") || top == QLatin1String("th")))
                || (tag == QLatin1String("tr") && top == QLatin1String("tr"))
                || (tag == QLatin1String("p") && top == QLatin1String("p")))
                stack.removeLast();
        }

        WebNode nd;
        nd.tag = tag;
        int pos = ep;
        const int m = inner.size();
        while (pos < m) {
            while (pos < m && inner.at(pos).isSpace()) ++pos;
            if (pos >= m) break;
            if (inner.at(pos) == QLatin1Char('/')) { ++pos; continue; }
            const int as = pos;
            while (pos < m && !inner.at(pos).isSpace() && inner.at(pos) != QLatin1Char('=')
                   && inner.at(pos) != QLatin1Char('/')) ++pos;
            const QString an = inner.mid(as, pos - as).toLower();
            while (pos < m && inner.at(pos).isSpace()) ++pos;
            QString av;
            if (pos < m && inner.at(pos) == QLatin1Char('=')) {
                ++pos;
                while (pos < m && inner.at(pos).isSpace()) ++pos;
                if (pos < m && (inner.at(pos) == QLatin1Char('"') || inner.at(pos) == QLatin1Char('\''))) {
                    const QChar quote = inner.at(pos);
                    ++pos;
                    const int vs = pos;
                    while (pos < m && inner.at(pos) != quote) ++pos;
                    av = inner.mid(vs, pos - vs);
                    if (pos < m) ++pos;
                } else {
                    const int vs = pos;
                    while (pos < m && !inner.at(pos).isSpace()) ++pos;
                    av = inner.mid(vs, pos - vs);
                }
            }
            if (an.isEmpty()) continue;
            nd.attrs.insert(an, decodeHtmlEntities(av));
        }
        nd.id = nd.attrs.value(QStringLiteral("id")).trimmed();
        const QString cl = nd.attrs.value(QStringLiteral("class")).trimmed();
        if (!cl.isEmpty())
            nd.classes = cl.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);

        const int idx = nodes.size();
        nd.parent = stack.isEmpty() ? -1 : stack.last();
        const int par = nd.parent;
        nodes.append(nd);
        if (par >= 0) nodes[par].children.append(idx);

        const bool selfClose = inner.endsWith(QLatin1Char('/')) || webVoidTags().contains(tag);
        if (!selfClose) stack.append(idx);
    }
}

struct CssSimple {
    QString tag;
    QString id;
    QStringList classes;
    QVector<QPair<QString, QString>> attrs;
};

struct CssStep {
    int comb = 0;        // 0 第一个；1 后代；2 直接子元素
    CssSimple sel;
};

static bool webCssParseSimple(const QString &tok, CssSimple &s)
{
    s = CssSimple();
    int i = 0;
    const int n = tok.size();
    if (n == 0) return false;
    auto readIdent = [&tok, &i](const QString &stops) -> QString {
        const int st = i;
        while (i < tok.size() && !stops.contains(tok.at(i))) ++i;
        return tok.mid(st, i - st);
    };
    if (i < n && tok.at(i) != QLatin1Char('#') && tok.at(i) != QLatin1Char('.') && tok.at(i) != QLatin1Char('[')) {
        const QString t = readIdent(QStringLiteral("#.["));
        if (!t.isEmpty()) s.tag = t.toLower();
    }
    while (i < n) {
        const QChar c = tok.at(i);
        if (c == QLatin1Char('#')) {
            ++i;
            s.id = readIdent(QStringLiteral("#.["));
        } else if (c == QLatin1Char('.')) {
            ++i;
            const QString cl = readIdent(QStringLiteral("#.["));
            if (!cl.isEmpty()) s.classes.append(cl);
        } else if (c == QLatin1Char('[')) {
            ++i;
            const QString body = readIdent(QStringLiteral("]"));
            if (i < n && tok.at(i) == QLatin1Char(']')) ++i;
            const int eq = body.indexOf(QLatin1Char('='));
            if (eq >= 0) {
                QString v = body.mid(eq + 1).trimmed();
                if (v.size() >= 2 && (v.startsWith(QLatin1Char('"')) || v.startsWith(QLatin1Char('\'')))
                    && v.endsWith(v.at(0)))
                    v = v.mid(1, v.size() - 2);
                s.attrs.append(qMakePair(body.left(eq).trimmed().toLower(), v));
            } else if (!body.trimmed().isEmpty()) {
                s.attrs.append(qMakePair(body.trimmed().toLower(), QString()));
            }
        } else {
            ++i;
        }
    }
    return !s.tag.isEmpty() || !s.id.isEmpty() || !s.classes.isEmpty() || !s.attrs.isEmpty();
}

static QVector<QVector<CssStep>> webCssParse(const QString &selector)
{
    QVector<QVector<CssStep>> out;
    const QStringList groups = selector.split(QLatin1Char(','));
    for (const QString &g0 : groups) {
        const QString g = g0.trimmed();
        if (g.isEmpty()) continue;
        QVector<CssStep> steps;
        bool pendingGt = false;
        int i = 0;
        const int n = g.size();
        while (i < n) {
            const QChar c = g.at(i);
            if (c.isSpace()) { ++i; continue; }
            if (c == QLatin1Char('>')) { ++i; pendingGt = true; continue; }
            if (c == QLatin1Char('+') || c == QLatin1Char('~')) { ++i; continue; }
            const int st = i;
            int depth = 0;
            while (i < n) {
                const QChar d = g.at(i);
                if (d == QLatin1Char('[')) ++depth;
                else if (d == QLatin1Char(']') && depth > 0) --depth;
                else if (depth == 0 && (d.isSpace() || d == QLatin1Char('>'))) break;
                ++i;
            }
            const QString tok = g.mid(st, i - st);
            CssSimple simple;
            if (!webCssParseSimple(tok, simple)) continue;
            CssStep stp;
            stp.comb = steps.isEmpty() ? 0 : (pendingGt ? 2 : 1);
            stp.sel = simple;
            steps.append(stp);
            pendingGt = false;
        }
        if (!steps.isEmpty()) out.append(steps);
    }
    return out;
}

static bool webCssSimpleMatch(const WebNode &nd, const CssSimple &s)
{
    if (!s.tag.isEmpty() && s.tag != QLatin1String("*") && nd.tag != s.tag) return false;
    if (!s.id.isEmpty() && nd.id != s.id) return false;
    for (const QString &c : s.classes)
        if (!nd.classes.contains(c)) return false;
    for (const auto &a : s.attrs) {
        if (!nd.attrs.contains(a.first)) return false;
        if (!a.second.isEmpty() && nd.attrs.value(a.first) != a.second) return false;
    }
    return true;
}

static bool webCssMatch(const QVector<WebNode> &nodes, int idx, const QVector<CssStep> &steps, int si)
{
    if (idx < 0 || idx >= nodes.size()) return false;
    if (!webCssSimpleMatch(nodes.at(idx), steps.at(si).sel)) return false;
    if (si == 0) return true;
    if (steps.at(si).comb == 2) {
        const int par = nodes.at(idx).parent;
        return par >= 0 && webCssMatch(nodes, par, steps, si - 1);
    }
    int par = nodes.at(idx).parent;
    while (par >= 0) {
        if (webCssMatch(nodes, par, steps, si - 1)) return true;
        par = nodes.at(par).parent;
    }
    return false;
}

static const QSet<QString> &webBlockTags()
{
    static const QSet<QString> s = {
        QStringLiteral("address"), QStringLiteral("article"), QStringLiteral("aside"), QStringLiteral("blockquote"),
        QStringLiteral("dd"), QStringLiteral("div"), QStringLiteral("dl"), QStringLiteral("dt"),
        QStringLiteral("fieldset"), QStringLiteral("figcaption"), QStringLiteral("figure"), QStringLiteral("footer"),
        QStringLiteral("form"), QStringLiteral("h1"), QStringLiteral("h2"), QStringLiteral("h3"),
        QStringLiteral("h4"), QStringLiteral("h5"), QStringLiteral("h6"), QStringLiteral("header"),
        QStringLiteral("hr"), QStringLiteral("li"), QStringLiteral("main"), QStringLiteral("nav"),
        QStringLiteral("ol"), QStringLiteral("p"), QStringLiteral("pre"), QStringLiteral("section"),
        QStringLiteral("table"), QStringLiteral("tbody"), QStringLiteral("td"), QStringLiteral("tfoot"),
        QStringLiteral("th"), QStringLiteral("thead"), QStringLiteral("tr"), QStringLiteral("ul")
    };
    return s;
}

// 节点文本压成一行：块级子元素之间用 " | " 分隔（卡片字段自然分开），空白折叠
static QString webNodeText(const QVector<WebNode> &nodes, int idx, int depth = 0)
{
    if (idx < 0 || idx >= nodes.size() || depth > 80) return QString();
    const WebNode &nd = nodes.at(idx);
    QString out;
    if (!nd.text.isEmpty()) out += nd.text;
    for (int c : nd.children) {
        const QString ct = webNodeText(nodes, c, depth + 1).trimmed();
        if (ct.isEmpty()) continue;
        if (!out.isEmpty() && !out.endsWith(QLatin1Char(' ')) && !out.endsWith(QStringLiteral("| "))) {
            if (webBlockTags().contains(nodes.at(c).tag)) out += QStringLiteral(" | ");
            else if (!out.endsWith(QLatin1Char('\n'))) out += QLatin1Char(' ');
        }
        out += ct;
    }
    out.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    out.replace(QRegularExpression(QStringLiteral("(?:\\s*\\|\\s*)+")), QStringLiteral(" | "));
    return out.trimmed();
}

// 按钮类链接文字（「查看文档」「查看详情」「下载」…）：列表成表时别混进计数/描述列，链接地址另附在行尾
static bool webIsActionLinkText(const QString &t)
{
    const QString s = t.simplified();
    if (s.isEmpty() || s.size() > 10) return false;
    if (s == QStringLiteral("文档") || s == QStringLiteral("API") || s == QStringLiteral("接口文档"))
        return true;
    static const QStringList kws = {
        QStringLiteral("查看"), QStringLiteral("详情"), QStringLiteral("下载"),
        QStringLiteral("更多"), QStringLiteral("了解"), QStringLiteral("打开")
    };
    for (const QString &k : kws)
        if (s.contains(k)) return true;
    return false;
}

static QString webNodeTextNoActions(const QVector<WebNode> &nodes, int idx, int depth = 0)
{
    if (idx < 0 || idx >= nodes.size() || depth > 80) return QString();
    const WebNode &nd = nodes.at(idx);
    if (nd.tag == QLatin1String("a") && webIsActionLinkText(webNodeText(nodes, idx, depth)))
        return QString();
    QString out;
    if (!nd.text.isEmpty()) out += nd.text;
    for (int c : nd.children) {
        const QString ct = webNodeTextNoActions(nodes, c, depth + 1).trimmed();
        if (ct.isEmpty()) continue;
        if (!out.isEmpty() && !out.endsWith(QLatin1Char(' ')) && !out.endsWith(QStringLiteral("| "))) {
            if (webBlockTags().contains(nodes.at(c).tag)) out += QStringLiteral(" | ");
            else if (!out.endsWith(QLatin1Char('\n'))) out += QLatin1Char(' ');
        }
        out += ct;
    }
    out.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    out.replace(QRegularExpression(QStringLiteral("(?:\\s*\\|\\s*)+")), QStringLiteral(" | "));
    return out.trimmed();
}

static QString webResolveHref(const QUrl &base, const QString &href0)
{
    const QString href = href0.trimmed();
    if (href.isEmpty()) return QString();
    if (href.startsWith(QLatin1Char('#')) || href.startsWith(QStringLiteral("javascript:"), Qt::CaseInsensitive)
        || href.startsWith(QStringLiteral("mailto:"), Qt::CaseInsensitive)
        || href.startsWith(QStringLiteral("data:"), Qt::CaseInsensitive))
        return QString();
    return base.isValid() ? base.resolved(QUrl(href)).toString() : href;
}

static void webCollectLinks(const QVector<WebNode> &nodes, int idx, const QUrl &base,
                            QVector<QPair<QString, QString>> &out, int depth = 0)
{
    if (idx < 0 || idx >= nodes.size() || depth > 80) return;
    const WebNode &nd = nodes.at(idx);
    if (nd.tag == QLatin1String("a")) {
        const QString abs = webResolveHref(base, nd.attrs.value(QStringLiteral("href")));
        if (!abs.isEmpty()) {
            QString text = webNodeText(nodes, idx, depth).simplified();
            if (text.isEmpty()) text = abs;
            out.append(qMakePair(text, abs));
        }
    }
    for (int c : nd.children) webCollectLinks(nodes, c, base, out, depth + 1);
}

static QString webJsonValBrief(const QJsonValue &v)
{
    if (v.isString()) {
        QString s = v.toString().simplified();
        if (s.size() > 36) s = s.left(36) + QStringLiteral("…");
        return QStringLiteral("\"%1\"").arg(s);
    }
    if (v.isBool()) return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (v.isNull()) return QStringLiteral("null");
    if (v.isDouble()) return QString::number(v.toDouble());
    if (v.isObject()) return QStringLiteral("{…%1 键}").arg(v.toObject().size());
    if (v.isArray()) return QStringLiteral("[…%1 项]").arg(v.toArray().size());
    return QString();
}

static QString webJsonSummary(const QJsonDocument &doc)
{
    QStringList parts;
    if (doc.isObject()) {
        const QJsonObject o = doc.object();
        parts << QStringLiteral("JSON 对象 · 顶层 %1 个键").arg(o.size());
        int shown = 0;
        for (auto it = o.constBegin(); it != o.constEnd() && shown < 14; ++it, ++shown)
            parts << QStringLiteral("  %1: %2").arg(it.key(), webJsonValBrief(it.value()));
        if (o.size() > shown) parts << QStringLiteral("  …（还有 %1 个键）").arg(o.size() - shown);
    } else if (doc.isArray()) {
        const QJsonArray a = doc.array();
        QString line = QStringLiteral("JSON 数组 · %1 项").arg(a.size());
        if (!a.isEmpty() && a.first().isObject()) {
            const QJsonObject o0 = a.first().toObject();
            QStringList ks;
            for (auto it = o0.constBegin(); it != o0.constEnd() && ks.size() < 16; ++it)
                ks << it.key();
            line += QStringLiteral(" · 首项字段: ") + ks.join(QStringLiteral(", "));
        }
        parts << line;
        for (int i = 0; i < qMin(a.size(), 2); ++i)
            parts << QStringLiteral("  [%1]: %2").arg(i).arg(webJsonValBrief(a.at(i)));
    }
    return parts.join(QLatin1Char('\n'));
}

// 行级 diff：只列新增/删除的行（缓存差异用）
static QString webMakeLineDiff(const QString &before, const QString &after, int maxLines = 80)
{
    const QStringList la = before.split(QLatin1Char('\n'));
    const QStringList lb = after.split(QLatin1Char('\n'));
    QHash<QString, int> ca, cb;
    for (const QString &x : la) { const QString k = x.trimmed(); if (!k.isEmpty()) ++ca[k]; }
    for (const QString &x : lb) { const QString k = x.trimmed(); if (!k.isEmpty()) ++cb[k]; }
    QStringList added, removed;
    QHash<QString, int> runB = cb;
    for (const QString &x : lb) {
        const QString k = x.trimmed();
        if (k.isEmpty()) continue;
        auto it = ca.find(k);
        if (it != ca.end() && it.value() > 0) --it.value();
        else added << x;
    }
    for (const QString &x : la) {
        const QString k = x.trimmed();
        if (k.isEmpty()) continue;
        auto it = runB.find(k);
        if (it != runB.end() && it.value() > 0) --it.value();
        else removed << x;
    }
    if (added.isEmpty() && removed.isEmpty()) return QStringLiteral("（仅空白/顺序有变化）");
    QStringList out;
    const int half = qMax(1, maxLines / 2);
    for (const QString &x : removed.mid(0, half)) out << QStringLiteral("- ") + x.left(180);
    for (const QString &x : added.mid(0, half)) out << QStringLiteral("+ ") + x.left(180);
    if (removed.size() + added.size() > out.size())
        out << QStringLiteral("…（共 -%1 / +%2 行，只列了部分）").arg(removed.size()).arg(added.size());
    return out.join(QLatin1Char('\n'));
}

// 站点一层链接发现：robots.txt → sitemap.xml → 首页同域链接
static QString webSiteDiscovery(const QString &urlIn, int maxChars, int skip)
{
    const QString url = webNormUrl(urlIn);
    const QUrl u(url);
    if (!u.isValid() || u.host().isEmpty())
        return QStringLiteral("错误：链接不合法：%1").arg(urlIn);
    const QString origin = webOriginOf(url);
    QStringList found;
    QSet<QString> seen;
    auto pushUrl = [&](const QString &raw, const QString &tag) {
        QString s = raw.trimmed();
        if (s.isEmpty()) return;
        if (s.startsWith(QStringLiteral("//"))) s = u.scheme() + QLatin1Char(':') + s;
        const QUrl qu(s);
        if (!qu.isValid() || qu.host().isEmpty()) return;
        QString norm = qu.toString(QUrl::RemoveFragment);
        if (norm.size() > 1 && norm.endsWith(QLatin1Char('/'))) norm.chop(1);
        if (seen.contains(norm)) return;
        seen.insert(norm);
        found << QStringLiteral("%1  %2").arg(tag, norm);
    };

    QString robotsTxt;
    {
        QString e2;
        const RawReply rr = fetchRawReply(origin + QStringLiteral("/robots.txt"), e2, 12000);
        if (rr.httpStatus == 200 && !rr.body.isEmpty()) robotsTxt = decodeBodyBytes(rr.body);
    }
    QStringList sitemaps;
    if (!robotsTxt.isEmpty()) {
        const QRegularExpression reSm(QStringLiteral("(?im)^\\s*Sitemap\\s*:\\s*(\\S+)"));
        auto it = reSm.globalMatch(robotsTxt);
        while (it.hasNext()) {
            const QString s = it.next().captured(1).trimmed();
            if (!s.isEmpty() && sitemaps.size() < 4) sitemaps << s;
        }
    }
    const bool hadRobots = !robotsTxt.trimmed().isEmpty();
    bool hadSitemap = false;
    QStringList trySitemaps = sitemaps;
    if (trySitemaps.isEmpty()) trySitemaps << origin + QStringLiteral("/sitemap.xml");
    QSet<QString> smSeen;
    for (const QString &sm : trySitemaps) {
        if (smSeen.contains(sm)) continue;
        smSeen.insert(sm);
        QString e2;
        const RawReply rr = fetchRawReply(sm, e2, 15000);
        if (rr.httpStatus != 200 || rr.body.isEmpty()) continue;
        const QString xml = decodeBodyBytes(rr.body);
        if (!xml.contains(QStringLiteral("<urlset"), Qt::CaseInsensitive)
            && !xml.contains(QStringLiteral("<sitemapindex"), Qt::CaseInsensitive))
            continue;
        hadSitemap = true;
        const QRegularExpression reLoc(QStringLiteral("<loc\\b[^>]*>\\s*([^<]+?)\\s*</loc>"),
                                       QRegularExpression::CaseInsensitiveOption);
        auto it = reLoc.globalMatch(xml);
        int cnt = 0;
        while (it.hasNext()) {
            pushUrl(decodeHtmlEntities(it.next().captured(1)), QStringLiteral("sitemap"));
            if (++cnt >= 400) break;
        }
    }

    WebPage home = fetchWebPage(url, false, true, 20000);
    if (home.error.isEmpty() && !home.html.isEmpty()) {
        QVector<WebNode> nodes;
        parseHtmlTree(home.html, nodes);
        const QUrl base(home.finalUrl.isEmpty() ? url : home.finalUrl);
        QVector<QPair<QString, QString>> lks;
        for (int i = 0; i < nodes.size(); ++i)
            if (nodes.at(i).parent < 0)
                webCollectLinks(nodes, i, base, lks);
        for (const auto &lk : lks) {
            const QUrl qu(lk.second);
            if (!webSameSiteHost(qu.host(), u.host())) continue;
            pushUrl(lk.second, QStringLiteral("首页"));
        }
    }

    QStringList out;
    out << QStringLiteral("站点链接发现：%1").arg(origin);
    if (home.error.isEmpty()) out << webMetaLine(home);
    out << QStringLiteral("（robots.txt：%1；sitemap：%2；去重后共 %3 个路径）")
               .arg(hadRobots ? QStringLiteral("有") : QStringLiteral("无"),
                    hadSitemap ? QStringLiteral("有") : QStringLiteral("无"))
               .arg(found.size());
    if (found.isEmpty()) {
        out << QStringLiteral("没有找到任何路径：robots/sitemap 不存在，首页也没抽到同域链接（可能首页也是 SPA 空壳）。");
        return out.join(QLatin1Char('\n'));
    }
    const int st = qBound(0, skip, found.size());
    int chars = 0;
    int shown = 0;
    for (int i = st; i < found.size(); ++i) {
        const QString &ln = found.at(i);
        if (chars + ln.size() + 1 > maxChars) {
            out << QStringLiteral("…（达到 %1 字符上限，续读把 p5 填 %2）").arg(maxChars).arg(i);
            break;
        }
        out << ln;
        chars += ln.size() + 1;
        ++shown;
    }
    if (shown == 0 && st < found.size()) out << QStringLiteral("…（p5=%1 已超过总数 %2）").arg(st).arg(found.size());
    return out.join(QLatin1Char('\n'));
}

// 老接口：只拿正文 + 是否失败（bysss 兜底等还在用）。
// llwye 的完整逻辑在 runLlwyeTool（带元信息/模式/缓存/续读）。
static QString fetchUrlText(const QString &url, const QString &kw, int maxChars, QString &err)
{
    WebPage p = fetchWebPage(url, false, true);
    if (!p.error.isEmpty() && p.html.isEmpty() && p.markdown.isEmpty()) {
        err = p.error;
        return QString();
    }
    const QString head = webMetaLine(p) + QLatin1Char('\n');
    QString text = p.markdown;
    if (text.trimmed().isEmpty()) {
        err = QStringLiteral("页面正文抽不出来（可能是纯 JS 渲染的站点）");
        return QString();
    }
    const int total = text.size();
    const QString k = kw.trimmed();
    if (!k.isEmpty()) {
        const QString snip = keywordSnippets(text, k, maxChars);
        if (snip.isEmpty())
            return head + QStringLiteral("（整页 %1 字符，没有一行包含「%2」。换个词，或者不带关键词读全文）")
                              .arg(total).arg(k);
        return head + snip + QStringLiteral("\n\n（整页 %1 字符，以上只留了含「%2」的片段）").arg(total).arg(k);
    }
    if (text.size() > maxChars)
        text = text.left(maxChars)
               + QStringLiteral("\n\n…（整页 %1 字符，这里截到 %2）").arg(total).arg(maxChars);
    return head + text;
}

// p2 提示词：整页交给指定模型（优先「审核」模型，失败再用同对话模型）按提示词提取要的内容，
// 主上下文只拿提取结果。网页全文只进这一次独立请求（Ai_post 自己建全新的 messages，不碰对话历史）；
// Ai_post 是阻塞网络调用，丢后台线程，当前线程转事件循环等，别把界面卡死。
static QString extractPageByModel(const QString &pageText, const QString &prompt,
                                  const QString &url, const QString &useModel,
                                  QString &err)
{
    if (!ai_ui) { err = QStringLiteral("ai_ui 为空（AI 模块还没初始化）"); return QString(); }
    if (useModel.isEmpty()) { err = QStringLiteral("模型名为空"); return QString(); }
    const int kMaxPage = 60000;                        // 送模型的正文上限
    QString body = pageText;
    const bool cut = body.size() > kMaxPage;
    if (cut) body = body.left(kMaxPage);

    const QString ask =
        QStringLiteral("你是网页内容提取助手。下面是一页网页的正文（markdown），请只根据正文按【提取要求】提取内容。\n"
                       "规则：不要编造正文里没有的信息；找不到就回答「页面里没有找到相关内容」；"
                       "直接输出提取结果，不要复述任务、不要寒暄；尽量简洁，保留必要的原文、数字、代码和链接。\n\n"
                       "【提取要求】\n%1\n\n【网页地址】\n%2\n\n【网页正文】\n%3%4")
            .arg(prompt, url, body,
                 cut ? QStringLiteral("\n…（正文过长，只提供了前 %1 字符）").arg(kMaxPage) : QString());

    const int timeoutMs = 180000;
    std::shared_future<QString> fut = std::async(std::launch::async, [useModel, ask, timeoutMs]() -> QString {
        return ai_ui ? ai_ui->Ai_post(useModel, ask, timeoutMs) : QString();
    }).share();

    QElapsedTimer tick;
    tick.start();
    const qint64 hardStop = qint64(timeoutMs) + 5000;
    for (;;) {
        if (fut.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const QString out = fut.get().trimmed();
            if (out.isEmpty()) err = QStringLiteral("模型没有返回内容");
            return out;
        }
        if (tick.elapsed() > hardStop) {
            err = QStringLiteral("等模型超时（%1 秒）").arg(timeoutMs / 1000);
            return QString();
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 12);
        QThread::msleep(4);
    }
}

// Ai_post 失败时会把错误文案塞进返回值（空串、配置错、接口报错…），提取结果要能认出来，
// 才能触发「换同对话模型再试一次」；正常提取结果不可能以这些固定错误前缀开头。
static bool aiExtractReplyFailed(const QString &reply)
{
    const QString t = reply.trimmed();
    if (t.isEmpty()) return true;
    if (t.startsWith(QStringLiteral("【"))
        && (t.contains(QStringLiteral("在模型列表不存在")) || t.contains(QStringLiteral("未设置接口"))))
        return true;
    if (t.contains(QStringLiteral("接口返回空")) || t.contains(QStringLiteral("接口返回错误json"))
        || t.contains(QStringLiteral("choices 为空")) || t.contains(QStringLiteral("没有返回内容")))
        return true;
    const QString low = t.left(600).toLower();
    static const QStringList bad = {
        QStringLiteral("invalid api key"), QStringLiteral("incorrect api key"),
        QStringLiteral("invalid_api_key"), QStringLiteral("unauthorized"),
        QStringLiteral("insufficient_quota"), QStringLiteral("insufficient quota"),
        QStringLiteral("rate limit"), QStringLiteral("model_not_found"),
        QStringLiteral("service unavailable"), QStringLiteral("bad gateway"),
        QStringLiteral("internal server error")
    };
    for (const QString &b : bad) if (low.contains(b)) return true;
    return false;
}

// llwye 主逻辑：首行元信息 + 模式（css= / re= / rehtml= / table / links / links=all / json / site / force）
// + 续读 offset（p5，或 p4 直接填数字）+ 批量（p1 多行 URL）。
static QString runLlwyeTool(const QString &urlArg, const QString &promptIn,
                            int maxChars, const QString &directiveIn, int offsetP5,
                            const QString &model)
{
    QString directive = directiveIn.trimmed();
    const QString prompt = promptIn.trimmed();
    bool force = false;
    if (directive.compare(QStringLiteral("force"), Qt::CaseInsensitive) == 0
        || directive.compare(QStringLiteral("刷新"), Qt::CaseInsensitive) == 0
        || directive.compare(QStringLiteral("nocache"), Qt::CaseInsensitive) == 0) {
        force = true;
        directive.clear();
    }

    // p4 直接填数字 = 续读偏移（和 p5 等价，哪个有值用哪个）
    int offset = offsetP5;
    if (offset <= 0) {
        bool ok = false;
        const int n = directive.toInt(&ok);
        if (ok && n > 0) { offset = n; directive.clear(); }
    }
    if (offset < 0) offset = 0;
    const int maxC = qBound(200, maxChars > 0 ? maxChars : 60000, 120000);

    // ── 批量：p1 里给了多个 URL（换行/空格/逗号分隔）──
    const QStringList rawParts = urlArg.split(QRegularExpression(QStringLiteral("[\\s，;；]+")), Qt::SkipEmptyParts);
    QStringList urls;
    for (const QString &x : rawParts) {
        if (x.contains(QStringLiteral("://")) || x.contains(QLatin1Char('.'))) urls << x.trimmed();
    }
    if (urls.size() >= 2) {
        const int kBatch = 12;
        const int totalN = urls.size();
        const int take = qMin(totalN, kBatch);
        QStringList out, fails;
        for (int i = 0; i < take; ++i) {
            WebPage p = fetchWebPage(urls.at(i), false, true, 15000);
            if (!p.error.isEmpty() && p.html.isEmpty() && p.markdown.isEmpty()) {
                fails << QStringLiteral("- %1：%2").arg(urls.at(i), p.error);
                continue;
            }
            if (p.status >= 400)
                fails << QStringLiteral("- %1：HTTP %2").arg(urls.at(i)).arg(p.status);
            QString block = QStringLiteral("[%1/%2] ").arg(i + 1).arg(totalN) + webMetaLine(p);
            QStringList lines;
            if (p.isJson) {
                lines << QStringLiteral("[JSON] ") + p.markdown.left(200).simplified();
            } else {
                const QStringList rawLines = p.markdown.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                for (const QString &ln : rawLines) {
                    const QString t = ln.simplified();
                    if (t.isEmpty()) continue;
                    lines << (t.size() > 220 ? t.left(220) + QStringLiteral("…") : t);
                    if (lines.size() >= 2) break;
                }
            }
            if (lines.isEmpty()) lines << QStringLiteral("（没抽到正文）");
            block += QLatin1Char('\n') + lines.join(QLatin1Char('\n'));
            out << block;
        }
        if (totalN > take)
            out << QStringLiteral("…（共 %1 个链接，本次只取前 %2 个；剩下的请分批再调）").arg(totalN).arg(take);
        QString res = out.join(QStringLiteral("\n\n"));
        if (!fails.isEmpty())
            res += QStringLiteral("\n\n失败列表（%1）：\n").arg(fails.size()) + fails.join(QLatin1Char('\n'));
        if (res.size() > maxC)
            res = res.left(maxC) + QStringLiteral("\n…（批量结果过长已截断）");
        return res;
    }

    const QString url = urls.isEmpty() ? urlArg.trimmed() : urls.first();
    if (url.isEmpty()) return QStringLiteral("错误：链接不能为空（p1）");

    // ── 解析 p4 指令 ──
    QString mode = QStringLiteral("auto");
    QString selector, pattern;
    bool linksAll = false;
    if (directive.startsWith(QStringLiteral("css="), Qt::CaseInsensitive)) {
        mode = QStringLiteral("css");
        selector = directive.mid(4).trimmed();
        if (selector.isEmpty())
            return QStringLiteral("错误：css= 后面要写选择器，例如 css=#listApi article");
    } else if (directive.startsWith(QStringLiteral("rehtml="), Qt::CaseInsensitive)) {
        mode = QStringLiteral("rehtml");
        pattern = directive.mid(7);
    } else if (directive.startsWith(QStringLiteral("re="), Qt::CaseInsensitive)) {
        mode = QStringLiteral("re");
        pattern = directive.mid(3);
    } else if (directive.compare(QStringLiteral("table"), Qt::CaseInsensitive) == 0
               || directive.compare(QStringLiteral("list"), Qt::CaseInsensitive) == 0) {
        mode = QStringLiteral("table");
    } else if (directive.compare(QStringLiteral("links"), Qt::CaseInsensitive) == 0
               || directive.compare(QStringLiteral("links=all"), Qt::CaseInsensitive) == 0
               || directive.compare(QStringLiteral("alllinks"), Qt::CaseInsensitive) == 0) {
        mode = QStringLiteral("links");
        linksAll = directive.contains(QStringLiteral("all"), Qt::CaseInsensitive);
    } else if (directive.compare(QStringLiteral("json"), Qt::CaseInsensitive) == 0) {
        mode = QStringLiteral("json");
    } else if (directive.compare(QStringLiteral("site"), Qt::CaseInsensitive) == 0
               || directive.compare(QStringLiteral("sitemap"), Qt::CaseInsensitive) == 0) {
        mode = QStringLiteral("site");
    } else if (!directive.isEmpty()) {
        // 模型可能直接把选择器塞进 p4（没带 css=）：看着像选择器就当 css 用
        const bool cssLike = directive.startsWith(QLatin1Char('#'))
                             || directive.startsWith(QLatin1Char('.'))
                             || directive.startsWith(QLatin1Char('['))
                             || QRegularExpression(QStringLiteral("^[A-Za-z][\\w-]*[#.\\[]")).match(directive).hasMatch()
                             || (directive.contains(QLatin1Char('>')) && directive.contains(QLatin1Char(' ')));
        if (cssLike) {
            mode = QStringLiteral("css");
            selector = directive;
        } else {
            return QStringLiteral("错误：看不懂 p4 指令「%1」。可用：css=选择器 / re=正则（匹配正文）/ rehtml=正则（匹配源码）/ "
                                  "table / links / links=all / json / site / force / 数字（续读偏移）").arg(directive);
        }
    }

    if (mode == QLatin1String("site"))
        return webSiteDiscovery(url, maxC, offset);

    WebPage p = fetchWebPage(url, force, true);
    if (!p.error.isEmpty() && p.html.isEmpty() && p.markdown.isEmpty()) {
        return QStringLiteral("错误：读不到这个页面 —— %1\nfetch: %2 → 未拿到响应").arg(p.error, url);
    }

    QStringList head;
    head << webMetaLine(p);
    if (p.status >= 400)
        head << QStringLiteral("⚠ HTTP %1：请求失败/页面不存在（下面若有正文只是服务端返回的错误页）").arg(p.status);
    else if (p.status >= 300 && p.status < 400)
        head << QStringLiteral("⚠ HTTP %1：重定向没有被跟随").arg(p.status);

    const bool isHtml = p.mime.contains(QStringLiteral("html"))
                        || p.html.left(600).contains(QStringLiteral("<html"), Qt::CaseInsensitive)
                        || p.html.left(600).contains(QStringLiteral("<body"), Qt::CaseInsensitive);
    bool isBinaryType = p.mime.startsWith(QStringLiteral("image/"))
                        || p.mime.startsWith(QStringLiteral("audio/"))
                        || p.mime.startsWith(QStringLiteral("video/"))
                        || p.mime.startsWith(QStringLiteral("font/"))
                        || p.mime.contains(QStringLiteral("pdf"))
                        || p.mime.contains(QStringLiteral("octet-stream"))
                        || p.mime.contains(QStringLiteral("zip"));
    // Content-Type 会撒谎（text/html / text/plain / 空的 却回 PNG、zip、PDF…）→ 再按响应体头 512 字节
    // 的魔数兜底（sniffHeadFormat 与 read_file 的 hex 模式共用）；「文本」类或 #! 脚本才放行
    QString sniff;
    if (!p.head.isEmpty()) {
        sniff = sniffHeadFormat(p.head);
        const bool sniffText = sniff.contains(QStringLiteral("文本"))
                               || sniff.startsWith(QStringLiteral("脚本"));
        if (!sniffText) isBinaryType = true;
    }
    if (isBinaryType) {
        const QString mimeShown = p.mime.isEmpty() ? QStringLiteral("（无）") : p.mime;
        const QString sniffShown = sniff.isEmpty() ? QString()
                                                   : QStringLiteral("，实际内容识别为 %1").arg(sniff);
        return head.join(QLatin1Char('\n'))
               + QStringLiteral("\n（这不是网页/文本：Content-Type 是 %1%2，%3 字节。要看内容请用下载/read_file 一类工具）")
                     .arg(mimeShown, sniffShown).arg(p.bytes);
    }

    const int headWarnFrom = head.size();   // 这之后追加的是 SPA/软404/列表结构提示，内容未变时不必重复刷
    if (isHtml) {
        // 先判软 404：命中就别再吐「SPA，建议找 XHR 接口」——那会把人引去猜不存在的 JSON 接口
        const QString s404 = webSoft404Warning(p);
        if (!s404.isEmpty()) {
            head << s404;
        } else {
            const QString sw = webSpaWarning(p);
            if (!sw.isEmpty()) head << sw;
        }
        const QString hint = webListHint(p);
        if (!hint.isEmpty()) head << hint;
    }

    // 内容未变（304 或 md5 相同）：不论正文/JSON/table/css/links/re 模式，都只回元信息一句，
    // 别把整页正文或整张表重打一遍烧上下文；要强制重出填 p4=force。
    if (!force && (p.unchanged || p.notModified) && offset == 0 && prompt.isEmpty()) {
        QStringList out = head.mid(0, headWarnFrom);   // 只留 fetch 摘要行（省略 SPA/软404/列表提示等重复警告）
        const QString when = p.cachedAtMs > 0
            ? QStringLiteral("（上次 %1）").arg(QDateTime::fromMSecsSinceEpoch(p.cachedAtMs)
                                                .toString(QStringLiteral("yyyy-MM-dd HH:mm")))
            : QString();
        out << QStringLiteral("（内容与上次读取相同，未变化%1，省略正文/结果；要全文或重新输出请加 p4=force）").arg(when);
        return out.join(QLatin1Char('\n'));
    }

    // ── JSON 直出 ──
    auto buildJsonOut = [&]() -> QString {
        QJsonParseError pe;
        const QJsonDocument doc = QJsonDocument::fromJson(p.html.trimmed().toUtf8(), &pe);
        if (pe.error != QJsonParseError::NoError)
            return head.join(QLatin1Char('\n'))
                   + QStringLiteral("\n不是合法 JSON（%1），按纯文本返回：\n\n").arg(pe.errorString())
                   + p.markdown.mid(qMin(offset, p.markdown.size()), maxC);
        QStringList out = head;
        out << webJsonSummary(doc);
        const QString pretty = QString::fromUtf8(doc.toJson(QJsonDocument::Indented));
        const int tot = pretty.size();
        const int st = qMin(offset, tot);
        QString body = pretty.mid(st, maxC);
        out << QStringLiteral("--- JSON（共 %1 字符）---").arg(tot) << body;
        if (st + body.size() < tot)
            out << QStringLiteral("…（JSON 已截到 %1/%2 字符；续读把 p5 填 %3）")
                       .arg(st + body.size()).arg(tot).arg(st + body.size());
        return out.join(QLatin1Char('\n'));
    };
    if (mode == QLatin1String("json") || (mode == QLatin1String("auto") && prompt.isEmpty() && p.isJson))
        return buildJsonOut();

    // ── 链接清单（紧凑模式）──
    if (mode == QLatin1String("links")) {
        if (!isHtml || p.html.isEmpty())
            return head.join(QLatin1Char('\n')) + QStringLiteral("\n错误：页面不是 HTML，没法提取链接");
        QVector<WebNode> nodes;
        parseHtmlTree(p.html, nodes);
        const QUrl base(p.finalUrl.isEmpty() ? p.askedUrl : p.finalUrl);
        QVector<QPair<QString, QString>> all;
        for (int i = 0; i < nodes.size(); ++i)
            if (nodes.at(i).parent < 0) webCollectLinks(nodes, i, base, all);
        QVector<QPair<QString, QString>> keep;
        QSet<QString> seenUrl;
        for (const auto &lk : all) {
            const QUrl qu(lk.second);
            if (!linksAll && !webSameSiteHost(qu.host(), base.host())) continue;
            QString key = lk.second;
            const int hash = key.indexOf(QLatin1Char('#'));
            if (hash >= 0) key = key.left(hash);
            if (seenUrl.contains(key)) continue;
            seenUrl.insert(key);
            keep.append(qMakePair(lk.first.simplified(), lk.second));
        }
        const int n = keep.size();
        const int st = qBound(0, offset, n);
        QStringList out = head;
        QString intro = QStringLiteral("链接清单（%1）：去重后共 %2 个").arg(
            linksAll ? QStringLiteral("全部") : QStringLiteral("同域")).arg(n);
        if (n > 0) intro += QStringLiteral("，显示第 %1-%2 个").arg(st + 1).arg(qMin(n, st + 400));
        if (st + 400 < n) intro += QStringLiteral("；续读 p5=%1").arg(st + 400);
        out << intro;
        int chars = 0, shown = 0;
        const int lim = qMin(n, st + 400);
        for (int i = st; i < lim; ++i) {
            const QString line = QStringLiteral("%1. %2 — %3")
                                     .arg(i + 1).arg(keep.at(i).first.left(120), keep.at(i).second);
            if (chars + line.size() + 1 > maxC) {
                out << QStringLiteral("…（达到 %1 字符上限，续读 p5=%2）").arg(maxC).arg(i);
                break;
            }
            out << line;
            chars += line.size() + 1;
            ++shown;
        }
        if (shown == 0 && n > 0)
            out << QStringLiteral("…（p5=%1 超过链接总数 %2）").arg(st).arg(n);
        return out.join(QLatin1Char('\n'));
    }

    // ── 选择器提取 css= ──
    if (mode == QLatin1String("css")) {
        if (!isHtml || p.html.isEmpty())
            return head.join(QLatin1Char('\n')) + QStringLiteral("\n错误：页面不是 HTML，css= 只能用在这类页面上");
        QVector<WebNode> nodes;
        parseHtmlTree(p.html, nodes);
        const QVector<QVector<CssStep>> sel = webCssParse(selector);
        if (sel.isEmpty())
            return head.join(QLatin1Char('\n')) + QStringLiteral("\n错误：CSS 选择器写法看不懂：%1").arg(selector);
        QVector<int> hits;
        for (int i = 0; i < nodes.size(); ++i) {
            for (const auto &g : sel) {
                if (!g.isEmpty() && webCssMatch(nodes, i, g, g.size() - 1)) { hits.append(i); break; }
            }
            if (hits.size() >= 500) break;
        }
        if (hits.isEmpty())
            return head.join(QLatin1Char('\n'))
                   + QStringLiteral("\n选择器 `%1` 没有匹配到任何节点（页面共 %2 个元素）。可先用 p4=links 或 p4=table 看结构。")
                         .arg(selector).arg(nodes.size());
        const int n = hits.size();
        const int st = qBound(0, offset, n);
        QStringList out = head;
        QString intro = QStringLiteral("选择器 `%1` 匹配 %2 个节点").arg(selector).arg(n);
        if (n > 0) intro += QStringLiteral("，显示第 %1-%2 个").arg(st + 1).arg(qMin(n, st + 200));
        if (st + 200 < n) intro += QStringLiteral("；续读 p5=%1").arg(st + 200);
        out << intro;
        int chars = 0, shown = 0;
        const QUrl base(p.finalUrl.isEmpty() ? p.askedUrl : p.finalUrl);
        const int lim = qMin(n, st + 200);
        for (int k = st; k < lim; ++k) {
            const int idx = hits.at(k);
            const WebNode &nd = nodes.at(idx);
            QString txt = webNodeText(nodes, idx);
            if (txt.size() > 600) txt = txt.left(600) + QStringLiteral("…");
            QVector<QPair<QString, QString>> lks;
            webCollectLinks(nodes, idx, base, lks);
            QString line = QStringLiteral("%1. <%2> %3").arg(k + 1).arg(nd.tag, txt);
            if (!lks.isEmpty()) {
                QStringList parts;
                for (int li = 0; li < qMin(lks.size(), 4); ++li)
                    parts << QStringLiteral("%1 (%2)").arg(lks.at(li).first.left(60), lks.at(li).second);
                line += QStringLiteral("  ↪ ") + parts.join(QStringLiteral(" ; "));
            }
            if (chars + line.size() + 1 > maxC) {
                out << QStringLiteral("…（达到 %1 字符上限，续读 p5=%2）").arg(maxC).arg(k);
                break;
            }
            out << line;
            chars += line.size() + 1;
            ++shown;
        }
        if (shown == 0 && n > 0)
            out << QStringLiteral("…（p5=%1 超过节点总数 %2）").arg(st).arg(n);
        return out.join(QLatin1Char('\n'));
    }

    // ── 正则提取 re= / rehtml= ──
    // re= 默认匹配正文（markdown）；正文无匹配时自动回退到 HTML 源码再试一次并标注，
    // 省得像以前那样只说「正文里没有匹配」用户还得自己换 rehtml=。
    if (mode == QLatin1String("re") || mode == QLatin1String("rehtml")) {
        bool fromHtml = (mode == QLatin1String("rehtml"));
        if (pattern.trimmed().isEmpty())
            return head.join(QLatin1Char('\n')) + QStringLiteral("\n错误：re= 后面要写正则表达式");
        const QRegularExpression re(pattern, QRegularExpression::MultilineOption);
        if (!re.isValid())
            return head.join(QLatin1Char('\n'))
                   + QStringLiteral("\n错误：正则语法不对：%1").arg(re.errorString());
        auto collect = [&re](const QString &s, int &totalOut) {
            QVector<QString> hits;
            totalOut = 0;
            auto it = re.globalMatch(s);
            while (it.hasNext()) {
                const QRegularExpressionMatch m = it.next();
                QString v;
                const int lastCap = m.lastCapturedIndex();
                if (lastCap >= 1) {
                    QStringList caps;
                    for (int gi = 1; gi <= lastCap; ++gi) {
                        const QString cap = m.captured(gi);
                        if (!cap.trimmed().isEmpty()) caps << cap;
                    }
                    v = caps.isEmpty() ? m.captured(0) : caps.join(QStringLiteral(" | "));
                } else {
                    v = m.captured(0);
                }
                v.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
                v = v.trimmed();
                if (v.isEmpty()) continue;
                ++totalOut;
                if (hits.size() < 2000) hits.append(v);
            }
            return hits;
        };
        QString src = fromHtml ? p.html : p.markdown;
        int totalCount = 0;
        QVector<QString> hits = collect(src, totalCount);
        QString note;
        if (totalCount == 0 && !fromHtml && !p.html.isEmpty()) {
            int htmlTotal = 0;
            const QVector<QString> htmlHits = collect(p.html, htmlTotal);
            if (htmlTotal > 0) {
                fromHtml = true;
                src = p.html;
                totalCount = htmlTotal;
                hits = htmlHits;
                note = QStringLiteral("（re= 在正文里没匹配，已自动改在 HTML 源码中匹配；以后可直接写 p4=rehtml=）");
            }
        }
        if (totalCount == 0)
            return head.join(QLatin1Char('\n'))
                   + QStringLiteral("\n正则 `%1` 在正文（%2 字符）和 HTML 源码（%3 字符）里都没有匹配。"
                                    "若是想匹配 HTML 标签/属性请用 p4=rehtml=；也可以先 p4=links 或 p4=table 看结构")
                         .arg(pattern).arg(p.markdown.size()).arg(p.html.size());
        const int n = totalCount;
        const int st = qBound(0, offset, n);
        QStringList out = head;
        QString intro = QStringLiteral("正则 `%1` 在%2中匹配 %3 处").arg(
            pattern, fromHtml ? QStringLiteral("HTML 源码") : QStringLiteral("正文")).arg(n);
        if (!note.isEmpty()) intro += note;
        if (n > 0) intro += QStringLiteral("，显示第 %1-%2 条").arg(st + 1).arg(qMin(n, st + 300));
        if (st + 300 < n) intro += QStringLiteral("；续读 p5=%1").arg(st + 300);
        out << intro;
        int chars = 0, shown = 0;
        const int lim = qMin(n, st + 300);
        for (int k = st; k < lim; ++k) {
            QString line = QStringLiteral("%1. %2").arg(k + 1).arg(hits.at(k));
            if (line.size() > 500) line = line.left(500) + QStringLiteral("…");
            if (chars + line.size() + 1 > maxC) {
                out << QStringLiteral("…（达到 %1 字符上限，续读 p5=%2）").arg(maxC).arg(k);
                break;
            }
            out << line;
            chars += line.size() + 1;
            ++shown;
        }
        if (shown == 0 && n > 0)
            out << QStringLiteral("…（p5=%1 超过匹配总数 %2）").arg(st).arg(n);
        return out.join(QLatin1Char('\n'));
    }

    // ── 列表页自动成表 table ──
    if (mode == QLatin1String("table")) {
        if (!isHtml || p.html.isEmpty())
            return head.join(QLatin1Char('\n')) + QStringLiteral("\n错误：页面不是 HTML，table 只能用在这类页面上");
        QVector<WebNode> nodes;
        parseHtmlTree(p.html, nodes);
        QVector<int> trs, arts, lis;
        for (int i = 0; i < nodes.size(); ++i) {
            const WebNode &nd = nodes.at(i);
            if (nd.tag == QLatin1String("tr")) {
                int tds = 0;
                for (int c : nd.children)
                    if (nodes.at(c).tag == QLatin1String("td") || nodes.at(c).tag == QLatin1String("th")) ++tds;
                if (tds >= 2) trs.append(i);
            } else if (nd.tag == QLatin1String("article")) {
                arts.append(i);
            } else if (nd.tag == QLatin1String("li")) {
                if (webNodeText(nodes, i).size() >= 8) lis.append(i);
            }
        }
        QString kind;
        QVector<int> items;
        if (trs.size() >= 3) { kind = QStringLiteral("<tr>"); items = trs; }
        else if (arts.size() >= 3) { kind = QStringLiteral("<article>"); items = arts; }
        else if (lis.size() >= 5) { kind = QStringLiteral("<li>"); items = lis; }
        else {
            QHash<QString, QVector<int>> byClass;
            for (int i = 0; i < nodes.size(); ++i) {
                const WebNode &nd = nodes.at(i);
                if (nd.tag != QLatin1String("div") && nd.tag != QLatin1String("section")
                    && nd.tag != QLatin1String("a")) continue;
                for (const QString &cl : nd.classes)
                    if (cl.size() >= 3) byClass[cl].append(i);
            }
            QString bestCl;
            int bestN = 0;
            for (auto it = byClass.constBegin(); it != byClass.constEnd(); ++it) {
                const int cnt = it.value().size();
                if (cnt >= 3 && cnt <= 300 && cnt > bestN) { bestN = cnt; bestCl = it.key(); }
            }
            if (bestN >= 3) { kind = QStringLiteral(".") + bestCl; items = byClass.value(bestCl); }
        }
        if (items.isEmpty())
            return head.join(QLatin1Char('\n'))
                   + QStringLiteral("\n没有识别到重复的列表结构（article / li / tr / 公共 class）；可以改用 css= 选择器");
        const int n = items.size();
        const int st = qBound(0, offset, n);
        QStringList out = head;
        QString intro = QStringLiteral("列表成表：识别到 %1 条记录（%2）").arg(n).arg(kind);
        if (n > 0) intro += QStringLiteral("，显示第 %1-%2 条").arg(st + 1).arg(qMin(n, st + 200));
        if (st + 200 < n) intro += QStringLiteral("；续读 p5=%1").arg(st + 200);
        out << intro;
        int chars = 0, shown = 0;
        const QUrl base(p.finalUrl.isEmpty() ? p.askedUrl : p.finalUrl);
        const int lim = qMin(n, st + 200);
        for (int k = st; k < lim; ++k) {
            const int idx = items.at(k);
            const WebNode &nd = nodes.at(idx);
            QStringList cells;
            if (nd.tag == QLatin1String("tr")) {
                for (int c : nd.children) {
                    if (nodes.at(c).tag != QLatin1String("td") && nodes.at(c).tag != QLatin1String("th")) continue;
                    QString t = webNodeTextNoActions(nodes, c);
                    if (t.isEmpty()) continue;
                    if (t.size() > 200) t = t.left(200) + QStringLiteral("…");
                    cells << t;
                }
            } else {
                QStringList blocks;
                for (int c : nd.children) {
                    if (!webBlockTags().contains(nodes.at(c).tag)) continue;
                    const QString t = webNodeTextNoActions(nodes, c);
                    if (!t.isEmpty()) blocks << t;
                }
                if (blocks.size() >= 2 && blocks.size() <= 12) {
                    for (QString t : blocks) {
                        if (t.size() > 200) t = t.left(200) + QStringLiteral("…");
                        cells << t;
                    }
                } else {
                    QString t = webNodeTextNoActions(nodes, idx);
                    if (t.size() > 500) t = t.left(500) + QStringLiteral("…");
                    if (!t.isEmpty()) cells << t;
                }
            }
            QString line = QStringLiteral("%1. %2").arg(k + 1).arg(cells.join(QStringLiteral(" | ")));
            QVector<QPair<QString, QString>> lks;
            webCollectLinks(nodes, idx, base, lks);
            if (!lks.isEmpty() && !line.contains(lks.first().second))
                line += QStringLiteral(" | ") + lks.first().second;
            if (chars + line.size() + 1 > maxC) {
                out << QStringLiteral("…（达到 %1 字符上限，续读 p5=%2）").arg(maxC).arg(k);
                break;
            }
            out << line;
            chars += line.size() + 1;
            ++shown;
        }
        if (shown == 0 && n > 0)
            out << QStringLiteral("…（p5=%1 超过记录总数 %2）").arg(st).arg(n);
        return out.join(QLatin1Char('\n'));
    }

    // ── 正文 / 提示词提取 ──
    QString text = p.markdown;
    if (text.trimmed().isEmpty()) {
        QStringList out = head;
        out << QStringLiteral("页面正文抽不出来（可能需要 JS 渲染 / 是纯接口返回 / 响应不是网页；HTML 长度 %1 字符）")
                   .arg(p.html.size());
        return out.join(QLatin1Char('\n'));
    }

    // （「内容未变」的提前返回已在上方统一处理，这里只管有变化/强制刷新）
    if (!force && p.hasPrev && offset == 0 && prompt.isEmpty()) {
        QString diff = webMakeLineDiff(p.prevMarkdown, text, 80);
        if (diff.size() > maxC) diff = diff.left(maxC) + QStringLiteral("\n…（差异过长已截断；要看全文加 p4=force）");
        QStringList out = head;
        out << QStringLiteral("（页面与上次读取相比有变化，下面只列差异；要全文加 p4=force）") << diff;
        return out.join(QLatin1Char('\n'));
    }

    if (!prompt.isEmpty()) {
        const QString reviewModel = reviewModelFor(model);
        QString xerr;
        QString picked = extractPageByModel(text, prompt, p.askedUrl, reviewModel, xerr);
        bool failed = aiExtractReplyFailed(picked);
        QString why = failed ? (picked.isEmpty() ? xerr : picked.left(160)) : QString();
        if (failed && reviewModel != model) {
            QString xerr2;
            picked = extractPageByModel(text, prompt, p.askedUrl, model, xerr2);
            failed = aiExtractReplyFailed(picked);
            if (failed) {
                const QString why2 = picked.isEmpty() ? xerr2 : picked.left(160);
                why = QStringLiteral("审核模型(%1)：%2；同对话模型(%3)：%4")
                          .arg(reviewModel, why, model, why2);
            }
        }
        if (failed) {
            const int st0 = qMin(offset, text.size());
            QString raw = text.mid(st0, maxC);
            QStringList out = head;
            out << QStringLiteral("（模型提取失败：%1；下面直接返回原始网页内容）").arg(why) << QString() << raw;
            return out.join(QLatin1Char('\n'));
        }
        if (picked.size() > maxC)
            picked = picked.left(maxC) + QStringLiteral("\n…（提取结果过长已截断）");
        return head.join(QLatin1Char('\n')) + QStringLiteral("\n\n") + picked;
    }

    const int total = text.size();
    const int st = qMin(offset, total);
    if (st >= total) {
        return head.join(QLatin1Char('\n'))
               + QStringLiteral("\n（续读起点 p5=%1 已到/超过全文 %2 字符；从头读就留空 p5）").arg(st).arg(total);
    }
    const QString body = text.mid(st, maxC);
    const int endPos = st + body.size();
    QStringList out = head;
    if (total > maxC || st > 0)
        out << QStringLiteral("（正文共 %1 字符，本次显示第 %2-%3 字符）")
                   .arg(QLocale(QLocale::English).toString(total)).arg(st).arg(endPos);
    QString res = out.join(QLatin1Char('\n')) + QLatin1Char('\n') + body;
    if (endPos < total) {
        res += QStringLiteral("\n\n…（已截到 %1/%2 字符；续读把 p5 填 %3（不填提示词时），"
                              "或用 p2 提示词让模型提取重点）")
                   .arg(endPos).arg(total).arg(endPos);
        // 全文落一份本地文件：想分段细读可以直接 read_file，别反复重抓
        const QString dirPath = QCoreApplication::applicationDirPath() + QStringLiteral("/tmp/ai_web");
        QDir().mkpath(dirPath);
        const QString fn = dirPath + QLatin1Char('/')
                           + QString::fromLatin1(QCryptographicHash::hash(p.askedUrl.toUtf8(),
                                                                          QCryptographicHash::Md5).toHex().left(12))
                           + QStringLiteral(".md");
        QFile f(fn);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            f.write(text.toUtf8());
            f.close();
            const int lineCount = text.count(QLatin1Char('\n')) + 1;
            res += QStringLiteral("\n全文已存：%1（共 %2 行；接着读用 p5=偏移，如 p5=%3；"
                                  "要按行读才用 read_file，p2 是行号不是字符偏移）")
                       .arg(QDir::toNativeSeparators(fn)).arg(lineCount).arg(endPos);
        }
    }
    return res;
}

// 链接类型粗判（byss 结果标注：省得每个都点进去）
static QString webUrlKind(const QString &u)
{
    const QString low = u.toLower();
    const QString pathOnly = QUrl(low).path();
    if (pathOnly.endsWith(QStringLiteral(".pdf"))) return QStringLiteral("PDF");
    if (pathOnly.endsWith(QStringLiteral(".doc")) || pathOnly.endsWith(QStringLiteral(".docx")))
        return QStringLiteral("文档");
    if (pathOnly.endsWith(QStringLiteral(".xls")) || pathOnly.endsWith(QStringLiteral(".xlsx"))
        || pathOnly.endsWith(QStringLiteral(".csv")))
        return QStringLiteral("表格");
    static const QStringList vidHosts = {
        QStringLiteral("youtube.com"), QStringLiteral("youtu.be"), QStringLiteral("bilibili.com"),
        QStringLiteral("b23.tv"), QStringLiteral("v.qq.com"), QStringLiteral("douyin.com"),
        QStringLiteral("ixigua.com"), QStringLiteral("vimeo.com"), QStringLiteral("youku.com"),
        QStringLiteral("iqiyi.com"), QStringLiteral("twitch.tv")
    };
    const QString host = QUrl(low).host();
    for (const QString &h : vidHosts)
        if (host == h || host.endsWith(QLatin1Char('.') + h)) return QStringLiteral("视频");
    return QStringLiteral("网页");
}

// 搜索摘要蒸馏成最多 maxLines 行、每行约 lineChars 字（别整段 200 字塞上下文）
static QString webDistillBrief(const QString &text, int maxLines = 3, int lineChars = 70)
{
    const QString t = text.simplified();
    if (t.isEmpty()) return QString();
    QStringList parts;
    int start = 0;
    for (int i = 0; i < t.size() && parts.size() < maxLines; ++i) {
        const ushort c = t.at(i).unicode();
        const bool endPunct = (c == 0x3002 || c == 0xFF01 || c == 0xFF1F
                               || c == '!' || c == '?'
                               || (c == '.' && i + 1 < t.size() && t.at(i + 1).isSpace()));
        if (!endPunct) continue;
        const QString p = t.mid(start, i - start + (c == '.' ? 1 : 0)).trimmed();
        if (!p.isEmpty()) parts << p;
        start = i + 1;
    }
    if (parts.size() < maxLines) {
        const QString tail = t.mid(start).trimmed();
        if (!tail.isEmpty()) parts << tail;
    }
    QStringList lines;
    for (const QString &p : parts) {
        QString s = p;
        if (s.size() > lineChars) s = s.left(lineChars) + QStringLiteral("…");
        if (!s.isEmpty()) lines << s;
        if (lines.size() >= maxLines) break;
    }
    return lines.join(QLatin1Char('\n'));
}

// 必应 RSS（format=rss）返回干净的 title/link/description，比啃搜索结果页 HTML 稳得多
static QString bingSearchText(const QString &query, int page, QString &err, int maxChars = 30000)
{
    const QString q = query.trimmed();
    if (q.isEmpty()) { err = QStringLiteral("搜索关键词不能为空"); return QString(); }

    int first = (page <= 1 ? 0 : (page - 1) * 10);
    const QString url = QStringLiteral("https://cn.bing.com/search?q=%1&format=rss&first=%2")
                            .arg(QString::fromLatin1(QUrl::toPercentEncoding(q))).arg(first);

    const QByteArray body = fetchRawBody(url, err);
    if (body.isEmpty()) return QString();

    const QString xml = decodeBodyBytes(body);
    const QRegularExpression::PatternOptions CI = QRegularExpression::CaseInsensitiveOption;
    const QRegularExpression reItem(QStringLiteral("<item\\b[\\s\\S]*?</item>"), CI);

    QStringList out;
    int nItem = 0;
    QString totalHint;
    {
        const auto mt = QRegularExpression(QStringLiteral("<[^>]*totalResults[^>]*>\\s*(\\d+)\\s*<"), CI)
                            .match(xml);
        if (mt.hasMatch()) totalHint = QStringLiteral("，共约 %1 条").arg(mt.captured(1));
    }
    auto it = reItem.globalMatch(xml);
    while (it.hasNext()) {
        const QString item = it.next().captured(0);
        const auto grab = [&item, CI](const QString &tag) {
            const auto m = QRegularExpression(QStringLiteral("<%1\\b[^>]*>([\\s\\S]*?)</%1>").arg(tag), CI).match(item);
            if (!m.hasMatch()) return QString();
            QString v = m.captured(1);
            v.remove(QStringLiteral("<![CDATA["));
            v.remove(QStringLiteral("]]>"));
            v.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
            return decodeHtmlEntities(v).simplified();
        };
        const QString t = grab(QStringLiteral("title"));
        const QString l = grab(QStringLiteral("link"));
        const QString d = grab(QStringLiteral("description"));
        const QString pd = grab(QStringLiteral("pubDate"));
        if (t.isEmpty()) continue;
        ++nItem;
        QString dateTxt;
        if (!pd.isEmpty()) {
            const QDateTime dt = QDateTime::fromString(pd, Qt::RFC2822Date);
            dateTxt = dt.isValid() ? dt.toString(QStringLiteral("yyyy-MM-dd")) : pd.left(24);
        }
        QString line = QStringLiteral("%1. [%2] %3").arg(nItem).arg(webUrlKind(l), t);
        if (!dateTxt.isEmpty()) line += QStringLiteral("（%1）").arg(dateTxt);
        QString block = line + QLatin1Char('\n') + QStringLiteral("   ") + l;
        QString brief = webDistillBrief(d, 3, 70);
        if (!brief.isEmpty()) {
            brief.replace(QLatin1Char('\n'), QStringLiteral("\n     "));
            block += QStringLiteral("\n   摘要：") + brief;
        }
        out << block;
        if (nItem >= 10) break;
    }

    if (out.isEmpty()) {
        // RSS 没吐东西 → 退回读普通结果页
        QString err2;
        const QString fallback = fetchUrlText(
            QStringLiteral("https://cn.bing.com/search?q=%1&first=%2")
                .arg(QString::fromLatin1(QUrl::toPercentEncoding(q))).arg(first), QString(),
            maxChars, err2);
        if (!fallback.isEmpty())
            return QStringLiteral("（RSS 没结果，下面是搜索页正文）\n\n") + fallback;
        err = err2.isEmpty() ? QStringLiteral("没搜到结果，换个关键词") : err2;
        return QString();
    }

    QString r = QStringLiteral("必应「%1」· 第 %2 页 · 本页 %3 条%4 · %5")
                    .arg(q).arg(page).arg(nItem).arg(totalHint,
                        nItem >= 10 ? QStringLiteral("后面可能还有（下一页把 p2 填 %1）").arg(page + 1)
                                    : QStringLiteral("本页不足 10 条，应该没有下一页了"))
                + QStringLiteral("\n\n") + out.join(QStringLiteral("\n\n"));
    if (r.size() > maxChars) r = r.left(maxChars) + QStringLiteral("\n…（结果过长已截断）");
    return r;
}

// ── draw_image：用左栏「画图」下拉选的模型生成一张图，直接落进插件目录 ──
// 返回相对路径（assets/xxx.png），AI 拿这个路径去写代码 / plugin.json 引用。
// Ai_post3 内部是 std::future::get()，直接在 GUI 线程调会把窗口冻住（画图动辄 30~60 秒），
// 所以请求丢后台线程，本线程用 waitFutureUi 转事件循环等（见文件上方的说明）。
QByteArray AppWindow::postWaitUi(const QString &url, const QString &key,
                                 const QJsonObject &body, int timeoutMs)
{
    if (!ai_ui) return QByteArray();

    AiWidget *w = ai_ui;          // 全局指针，按值抓：后台线程不碰 this（窗口可能先关掉）
    std::shared_future<QByteArray> fut =
        std::async(std::launch::async, [w, url, key, body, timeoutMs]() {
            QJsonObject b = body;                    // Ai_post3 要的是非 const 引用
            return w ? w->Ai_post3(url, key, b, timeoutMs) : QByteArray();
        }).share();

    // 统一走 waitFutureUi：转事件循环等，中断/超时就把 future 丢进孤儿列表，不 join
    return waitFutureUi(fut, timeoutMs, [this]() { return qxzd || m_drawCancel; });
}


// ── draw_image 的尺寸参数 ──
// 模型对尺寸的接受度差别很大：直出接口认 "size":"1344x768"，chat 型绘图模型只认提示词里的
// 「16:9 宽幅」这种描述，还有的干脆只支持 1024x1024 一档。所以这里把用户/AI 给的写法
// 统一翻译成：① 一档「常见且兼容」的像素值（尽量贴 SDXL 那套桶尺寸）② 一句人话描述。
// 两种都送出去，谁认哪种就用哪种，全都不认的至少还有提示词兜底。
static bool parseDrawSize(const QString &rawIn, int *outW, int *outH, QString *outDesc)
{
    QString s = rawIn.trimmed().toLower();
    if (s.isEmpty()) return false;
    s.replace(QStringLiteral("×"), QStringLiteral("x"));
    s.replace(QStringLiteral("＊"), QStringLiteral("x"));
    s.replace(QStringLiteral("*"), QStringLiteral("x"));
    s.replace(QStringLiteral("乘"), QStringLiteral("x"));
    s.remove(QLatin1Char(' '));
    s.remove(QChar(0x3000));          // 全角空格
    if (s.isEmpty()) return false;

    auto snap8 = [](int v) { return qMax(8, (qBound(256, v, 4096) + 4) / 8 * 8); };
    auto put = [&](int w, int h, const QString &desc) {
        if (outW) *outW = w;
        if (outH) *outH = h;
        if (outDesc) *outDesc = desc;
        return true;
    };

    // ① 明确像素：1024x1024 / 512x768
    static const QRegularExpression rxPix(QStringLiteral("^(\\d{2,5})x(\\d{2,5})$"));
    QRegularExpressionMatch m = rxPix.match(s);
    if (m.hasMatch()) {
        const int w = snap8(m.captured(1).toInt());
        const int h = snap8(m.captured(2).toInt());
        return put(w, h, w == h ? QStringLiteral("正方形")
                                : (w > h ? QStringLiteral("横向长方形") : QStringLiteral("竖向长方形")));
    }

    // ② 比例：16:9 / 4:3 —— 先查常用档位，没登记的就按短边 1024 换算
    static const QRegularExpression rxRatio(QStringLiteral("^(\\d{1,2})[:：/](\\d{1,2})$"));
    m = rxRatio.match(s);
    if (m.hasMatch()) {
        const int a = m.captured(1).toInt(), b = m.captured(2).toInt();
        if (a > 0 && b > 0) {
            const QString key = QStringLiteral("%1:%2").arg(a).arg(b);
            static const QHash<QString, QSize> buckets = {
                { QStringLiteral("1:1"),  QSize(1024, 1024) },
                { QStringLiteral("4:3"),  QSize(1152, 896)  },
                { QStringLiteral("3:4"),  QSize(896, 1152)  },
                { QStringLiteral("5:4"),  QSize(1120, 896)  },
                { QStringLiteral("4:5"),  QSize(896, 1120)  },
                { QStringLiteral("3:2"),  QSize(1216, 832)  },
                { QStringLiteral("2:3"),  QSize(832, 1216)  },
                { QStringLiteral("16:9"), QSize(1344, 768)  },
                { QStringLiteral("9:16"), QSize(768, 1344)  },
                { QStringLiteral("21:9"), QSize(1536, 640)  },
                { QStringLiteral("9:21"), QSize(640, 1536)  },
            };
            QSize sz = buckets.value(key);
            if (!sz.isValid()) {
                const int shortEdge = 1024;
                sz = (a >= b) ? QSize(qRound(1024.0 * a / b), shortEdge)
                              : QSize(shortEdge, qRound(1024.0 * b / a));
            }
            const int w = snap8(sz.width()), h = snap8(sz.height());
            QString d;
            if (w == h)      d = QStringLiteral("正方形 1:1");
            else if (w > h)  d = QStringLiteral("横向宽幅 %1:%2").arg(qMax(a, b)).arg(qMin(a, b));
            else             d = QStringLiteral("竖向长图 %1:%2").arg(qMin(a, b)).arg(qMax(a, b));
            return put(w, h, d);
        }
    }

    // ③ 关键词
    struct Kw { const char *re; int w; int h; const char *desc; };
    static const Kw kws[] = {
        { "方图|方形|正方|头像|图标|圆图|square|icon|avatar|logo",      1024, 1024, "正方形" },
        { "横图|横版|横屏|宽幅|封面|横幅|banner|landscape|wide|cover",   1344,  768, "横向宽幅 16:9" },
        { "竖图|竖版|竖屏|手机|海报|全身|portrait|vertical|poster",      768, 1344, "竖向长图 9:16" },
    };
    for (const Kw &k : kws) {
        const QRegularExpression rx(QString::fromUtf8(k.re));
        if (rx.match(s).hasMatch())
            return put(k.w, k.h, QString::fromUtf8(k.desc));
    }
    return false;
}

// 读本地图 → data URL（图生图用）。上限 8MB：再大 base64 一撑，请求体就几 MB，
// 网关多半直接 413，不如在这里就说清楚。
static QString imageToDataUrl(const QString &pathIn, QString *err)
{
    const QFileInfo fi(pathIn);
    if (!fi.exists() || !fi.isFile()) {
        if (err) *err = QStringLiteral("文件不存在");
        return QString();
    }
    if (fi.size() > 8LL * 1024 * 1024) {
        if (err) *err = QStringLiteral("图片太大（%1 MB，上限 8MB，先压一下）").arg(fi.size() / 1024 / 1024);
        return QString();
    }
    QFile f(pathIn);
    if (!f.open(QIODevice::ReadOnly)) {
        if (err) *err = f.errorString();
        return QString();
    }
    const QByteArray bytes = f.readAll();
    f.close();
    if (bytes.isEmpty()) {
        if (err) *err = QStringLiteral("读出来是空的");
        return QString();
    }
    const char *mime = "image/png";
    if (bytes.startsWith(QByteArray("\xFF\xD8\xFF")))                      mime = "image/jpeg";
    else if (bytes.startsWith("GIF8"))                                     mime = "image/gif";
    else if (bytes.size() > 12 && bytes.startsWith("RIFF")
             && bytes.mid(8, 4) == "WEBP")                                 mime = "image/webp";
    return QStringLiteral("data:") + QString::fromLatin1(mime)
         + QStringLiteral(";base64,") + QString::fromLatin1(bytes.toBase64());
}

// 参考图可以一次给多张：逗号 / 分号 / 竖线 / 换行都能当分隔（Windows 路径里没有这些字符）
static QStringList splitRefImages(const QString &in)
{
    QString t = in.trimmed();
    // 有的模型直接把数组以 JSON 文本塞进来：["a.png","b.png"] → 拆成多行
    if (t.startsWith(QLatin1Char('[')) && t.endsWith(QLatin1Char(']'))) {
        const QJsonDocument d = QJsonDocument::fromJson(t.toUtf8());
        if (d.isArray()) {
            QStringList parts;
            for (const QJsonValue &v : d.array()) {
                const QString s = v.isString()
                                      ? v.toString().trimmed()
                                      : v.toObject().value(QStringLiteral("url")).toString().trimmed();
                if (!s.isEmpty()) parts << s;
            }
            t = parts.join(QLatin1Char('\n'));
        }
    }
    t.replace(QLatin1Char('|'),  QLatin1Char('\n'));
    t.replace(QLatin1Char(','),  QLatin1Char('\n'));
    t.replace(QLatin1Char(';'),  QLatin1Char('\n'));
    t.replace(QChar(0xFF0C),     QLatin1Char('\n'));    // ，
    t.replace(QChar(0xFF1B),     QLatin1Char('\n'));    // ；
    QStringList out;
    const QStringList parts = t.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &s0 : parts) {
        const QString s = s0.trimmed();
        if (!s.isEmpty()) out << s;
    }
    return out;
}

// 下载图片（二进制）。**不复用 fetchRawBody**：它的 Accept 是 text/html（抓网页用的），
// 少数 CDN 见「要网页却来拿图」会直接 403；这里按图片偏好要，并把状态码 / Qt 错误 /
// 最终地址一起带出来。
static QByteArray fetchImageBytes(const QString &urlIn, QString *err, int timeoutMs = 60000,
                                  const QHash<QString, QString> &extraHeaders = QHash<QString, QString>())
{
    QString url = urlIn.trimmed();
    if (url.isEmpty()) { if (err) *err = QStringLiteral("链接是空的"); return QByteArray(); }
    if (!url.contains(QStringLiteral("://"))) url.prepend(QStringLiteral("https://"));

    const QUrl u(url);
    if (!u.isValid() || u.host().isEmpty()) {
        if (err) *err = QStringLiteral("链接不合法：%1").arg(drawErrBrief(urlIn, 160));
        return QByteArray();
    }

    QHash<QString, QString> headers = extraHeaders;
    headers.insert(QStringLiteral("Accept"),
                   QStringLiteral("image/avif,image/webp,image/png,image/jpeg,image/*,*/*;q=0.8"));
    // 续传按字节偏移接，中间层要是又压一遍就对不上了
    headers.insert(QStringLiteral("Accept-Encoding"), QStringLiteral("identity"));

    const QString urlStr = u.toString();
    // 多久「没新数据」算卡死。慢不算失败，卡住才算 ——
    // 以前是 60 秒硬上限，2.2MB 的图在 35KB/s 的线路上收到 1.7MB 就被自己 abort，
    // 报出来是「HTTP 200，Operation canceled」，看着像防盗链，其实只是没下完。
    const int idleMs = qBound(8000, timeoutMs / 4, 20000);
    const int perTry = qMax(timeoutMs, 120000);           // 单次总时长硬上限

    // 单发一个请求（内部自带「卡住才算超时」）
    auto oneShot = [&](const QHash<QString, QString> &h, bool http11) -> RawReply {
        return waitRawUi(
            std::async(std::launch::async, [urlStr, h, perTry, idleMs, http11]() -> RawReply {
                try { return NetManager::instance()->getRaw(urlStr, h, perTry, idleMs, http11).get(); }
                catch (...) {
                    RawReply e;
                    e.errorString = QStringLiteral("请求抛出异常");
                    return e;
                }
            }).share(), perTry + 5000);
    };

    QString lastWhy;
    QElapsedTimer wall;
    wall.start();

    // ── ① 探一下：认不认 Range、整份多大。bytes=0-0 只花一个来回 ──
    QHash<QString, QString> probeH = headers;
    probeH.insert(QStringLiteral("Range"), QStringLiteral("bytes=0-0"));
    // 探测就走 HTTP/1.1：这条连接后面能直接被某个分段复用，少一次 TLS 握手
    const RawReply probe = oneShot(probeH, true);
    if (probe.httpStatus == 200) {
        // 服务器压根不认 Range：它已经把整份（或大半份）甩回来了
        if (probe.error == QNetworkReply::NoError && !probe.body.isEmpty())
            return probe.body;
        lastWhy = rawReplyBrief(probe, urlStr);       // 下到一半断了 → 后面串行重下
    } else if (probe.httpStatus != 206) {
        if (err) *err = rawReplyBrief(probe, urlStr);
        return QByteArray();
    }
    const qint64 total = (probe.httpStatus == 206)
                             ? (probe.rangeTotal > 0 ? probe.rangeTotal : -1)
                             : probe.contentLength;

    // ── ② 多连接分段 ──
    // 这个图床是**按单连接**限速的。同一张 2.2MB 的图实测：
    //   4 路 27s / 8 路 22s / 12 路 7.3s / 16 路 6.9s / 24 路 9.4s（段太小，握手开销反而变大）
    // → 每段目标 ~200KB、最多 16 段；段数再往上只会白花 RTT。
    // 分段请求一律强制 HTTP/1.1：h2 的多路复用会把分段挤回同一条 TCP，等于没分。
    // 8K 那种几十 MB 的图会自然变成 16 段（每段 2MB 上下），不用改代码。
    if (probe.httpStatus == 206 && total >= (512 * 1024)) {
        const qint64 kChunk = 200 * 1024;
        int want = int((total + kChunk - 1) / kChunk);
        want = qBound(2, want, 16);

        // 一次尝试：拿 segs 段拼一份完整的回来。有段 4xx/5xx/连不上就返回 false，
        // 外层换更少的段数再来 —— 连接开太多被服务器限流时，减半往往就通了。
        auto fetchSegs = [&](int segs, QByteArray *out) -> bool {
            const qint64 per = (total + segs - 1) / segs;
            QVector<qint64> base(segs), expect(segs);
            QVector<QByteArray> part(segs);
            for (int i = 0; i < segs; ++i) {
                base[i]   = i * per;
                expect[i] = qMin(per, total - base.at(i));
            }

            for (int round = 0; round < 3; ++round) {
                QVector<int> todo;
                for (int i = 0; i < segs; ++i)
                    if (qint64(part.at(i).size()) < expect.at(i)) todo.append(i);
                if (todo.isEmpty()) break;

                QVector<std::shared_future<RawReply>> futs;
                futs.reserve(todo.size());
                for (int i : todo) {
                    QHash<QString, QString> h = headers;
                    const qint64 s = base.at(i) + part.at(i).size();   // 这段已收多少就从哪接
                    const qint64 e = base.at(i) + expect.at(i) - 1;
                    h.insert(QStringLiteral("Range"), QStringLiteral("bytes=%1-%2").arg(s).arg(e));
                    futs.append(std::async(std::launch::async,
                                           [urlStr, h, perTry, idleMs]() -> RawReply {
                        try { return NetManager::instance()->getRaw(urlStr, h, perTry, idleMs, true).get(); }
                        catch (...) {
                            RawReply e2;
                            e2.errorString = QStringLiteral("请求抛出异常");
                            return e2;
                        }
                    }).share());
                }

                const QVector<RawReply> rs = waitRawSet(futs, perTry + 5000);
                bool bad = false;
                for (int k = 0; k < todo.size(); ++k) {
                    const int i = todo.at(k);
                    const RawReply &r = rs.at(k);
                    lastWhy = rawReplyBrief(r, urlStr);
                    if (r.httpStatus == 206) {
                        if (r.body.isEmpty()) continue;            // 这轮没进展，下一轮再来
                        part[i].append(r.body);
                        if (qint64(part.at(i).size()) > expect.at(i))
                            part[i].truncate(int(expect.at(i)));
                    } else if (r.httpStatus == 200 && r.error == QNetworkReply::NoError
                               && qint64(r.body.size()) >= total) {
                        *out = r.body;                             // 嘴上说不认 Range、其实给了整份
                        return true;
                    } else {
                        bad = true;                                // 4xx/5xx/连不上，别硬撑
                    }
                }
                if (bad) return false;                             // 交给外层降并发重试
            }

            qint64 got = 0;
            for (int i = 0; i < segs; ++i) got += part.at(i).size();
            if (got != total) return false;
            out->clear();
            out->reserve(int(total));
            for (int i = 0; i < segs; ++i) out->append(part.at(i));
            return out->size() == total;
        };

        QByteArray full;
        for (int segs = want; segs >= 2; segs = (segs > 2 ? qMax(2, segs / 2) : 0)) {
            if (fetchSegs(segs, &full)) return full;
        }
        lastWhy = QStringLiteral("多连接分段没成，改单连接：") + lastWhy;
    }

    // ── ③ 串行兜底：单连接 + 断点续传 ──
    QByteArray acc;                                       // 已收到的字节（跨尝试累积）
    qint64 gotTotal = total;                              // 服务器声明的总长度
    qint64 prevSize = -1;
    int stall = 0;

    const int maxTry = 4;
    for (int attempt = 0; attempt < maxTry && wall.elapsed() < 200000; ++attempt) {
        QHash<QString, QString> h = headers;
        if (!acc.isEmpty())
            h.insert(QStringLiteral("Range"), QStringLiteral("bytes=%1-").arg(acc.size()));
        // 前两次照默认走（能 h2 就 h2），之后强制 HTTP/1.1：
        // Qt 5.15 的 HTTP/2 在部分 CDN 上会「200 + 零字节 + Operation canceled」，换协议就正常。
        const RawReply r = oneShot(h, attempt >= 2);

        if (r.httpStatus != 200 && r.httpStatus != 206) {
            // 0 = 连不上；401/403/404/5xx = 服务器拒绝。这些重试也没用，直接收工。
            lastWhy = rawReplyBrief(r, urlStr);
            // 已经收满、只是这段「续传请求」被回 416 之类的：算成功，别把好数据丢掉
            if (gotTotal > 0 && acc.size() >= gotTotal) break;
            acc.clear();
            break;
        }
        if (r.httpStatus == 206 && !acc.isEmpty()) {
            acc.append(r.body);                 // 续传：接着上一段往下拼
        } else {
            acc = r.body;                       // 200 = 服务器没理 Range，这份就是完整开头
            if (r.contentLength > 0) gotTotal = r.contentLength;
        }
        if (gotTotal <= 0 && r.contentLength > 0) gotTotal = r.contentLength;
        lastWhy = rawReplyBrief(r, urlStr);

        if (r.error == QNetworkReply::NoError) {          // 正常收完
            if (gotTotal <= 0) gotTotal = acc.size();
            break;
        }
        if (acc.isEmpty()) break;                          // 一个字节都没拿到，别死循环
        // 连着两轮一个字节都没多出来 → 这链接真下不动了
        if (acc.size() == prevSize) { if (++stall >= 2) break; } else stall = 0;
        prevSize = acc.size();
    }

    if (acc.isEmpty()) {
        if (err) *err = lastWhy.isEmpty() ? QStringLiteral("没拿到任何数据") : lastWhy;
        return QByteArray();
    }
    if (gotTotal > 0 && acc.size() < gotTotal) {
        if (err) *err = QStringLiteral("只收到 %1 KB / 共 %2 KB，%3 秒后放弃（%4）")
                            .arg(acc.size() / 1024).arg(gotTotal / 1024)
                            .arg(wall.elapsed() / 1000).arg(lastWhy);
        return QByteArray();
    }
    return acc;
}

// 魔数判断「这真的是图片吗」。HTML 错误页/登录页也会 200 + 一大段正文，
// 以前会原样存成 .png，然后「已生成图片」地报成功。
static bool looksLikeImageBytes(const QByteArray &b)
{
    if (b.startsWith(QByteArray("\x89PNG", 4)))      return true;
    if (b.startsWith(QByteArray("\xFF\xD8\xFF", 3))) return true;
    if (b.startsWith("GIF8"))                        return true;
    if (b.size() > 12 && b.startsWith("RIFF") && b.mid(8, 4) == "WEBP") return true;
    if (b.startsWith("BM"))                          return true;   // BMP
    return false;
}

QString AppWindow::drawImageTool(const QString &promptIn, const QString &fileNameIn,
                                const QString &sizeIn, const QString &refIn, int countIn)
{
    const QString prompt = promptIn.trimmed();
    if (prompt.isEmpty()) return QStringLiteral("错误：draw_image 需要提示词 (p1)");
    if (m_dir.isEmpty())  return QStringLiteral("错误：还没打开插件目录，画出来的图没地方放");
    if (!ai_ui)           return QStringLiteral("错误：AI 模块还没初始化好");

    // 一次要几张：1-4（多了既慢又容易被网关截断）；直出接口用 n 字段，对话式模型只认提示词
    const int wantN = qBound(1, countIn <= 0 ? 1 : countIn, 4);

    // 记下开画时的目录：等待期间窗口是活的，用户可能切了插件/换了文件夹，
    // 出来的图必须落在**当初要的那个目录**，不能跟着 m_dir 跑到别处去。
    const QString outDir = m_dir;

    const QString model = (drawModelCombo && !drawModelCombo->currentText().isEmpty())
                              ? drawModelCombo->currentText()
                              : g_config[QStringLiteral("draw_model")].toString();
    if (model.isEmpty())
        return QStringLiteral("错误：左栏底部没选「画图」模型，先在那里选一个再让我画");

    // 找这个模型配了哪些接口（和 Ai_posts 一样：多接口多 key 轮着试）
    QList<int> ifaces;
    for (const auto &m : std::as_const(ai_ui->modelList))
        if (m.name == model) { ifaces = m.enabledInterfaceIndices; break; }
    if (ifaces.isEmpty())
        return QStringLiteral("错误：模型「%1」没配置接口，去 AI 设置里给它加一个").arg(model);

    // 等图期间用的是局部事件循环，窗口还活着 —— 「发送」按钮临时改成「中断」，
    // 点它就取消这次等待（不动 qxzd，别把整轮对话也一起中止）。
    struct BusyGuard {
        AppWindow *self;
        QPushButton *btn = nullptr;
        QLabel *lab = nullptr;
        QString old;
        BusyGuard(AppWindow *s, QPushButton *b, QLabel *l) : self(s), btn(b), lab(l) {
            self->m_drawing    = true;
            self->m_drawCancel = false;
            self->updateSendBtn();
            if (lab) { old = lab->text(); lab->setText(QStringLiteral("正在画图…（点「取消画图」停止等待）")); }
        }
        ~BusyGuard() {
            self->m_drawing = false;
            self->updateSendBtn();
            if (lab) lab->setText(old);
        }
    } busy(this, sendBtn, m_statusLabel);

    // 尺寸：能解析就同时塞进请求体（直出接口认 size）和提示词（chat 型模型只认文字）
    int sizeW = 0, sizeH = 0;
    QString sizeDesc;
    const bool hasSize = parseDrawSize(sizeIn, &sizeW, &sizeH, &sizeDesc);

    // ── 参考图（图生图 / 改图）──
    // 相对路径按**开画时**的插件目录算，支持绝对路径和 http 链接；最多带 4 张。
    QVector<QString> refUrls;
    QStringList refNames;
    qint64 refChars = 0;                     // base64 累计长度，太大网关直接 413
    const QStringList refList = splitRefImages(refIn);
    for (const QString &r : refList) {
        if (refUrls.size() >= 4) break;
        if (r.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
            || r.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
            || r.startsWith(QLatin1String("data:image"), Qt::CaseInsensitive)) {
            refUrls.append(r);
            refNames.append(r.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)
                                ? QStringLiteral("内联图") : r);
            continue;
        }
        QString path = QDir::fromNativeSeparators(r);
        if (!QFileInfo(path).isAbsolute()) path = QDir(outDir).filePath(path);
        QString e;
        const QString du = imageToDataUrl(path, &e);
        if (du.isEmpty())
            return QStringLiteral("错误：参考图读不了（%1）：%2\n"
                                  "路径要相对插件目录，或用绝对路径 / 图片链接；先用 list_files 看插件里有哪些图。")
                       .arg(QDir::toNativeSeparators(path), e);
        refUrls.append(du);
        refNames.append(QFileInfo(path).fileName());
        refChars += du.size();
        if (refChars > 16000000)
            return QStringLiteral("错误：参考图太大了（base64 合计超过 16MB，约 12MB 原图）。"
                                  "先压到 2MB 以内再改图，或一次少给几张。");
    }
    const bool hasImg = !refUrls.isEmpty();

    // 提示词这边也要说一遍：chat 型绘图模型根本不看 size 字段，只认文字。
    QString sendPrompt = prompt;
    if (hasSize) {
        sendPrompt += QStringLiteral("\n\n【画面尺寸】请按 %3 的比例出图（约 %1×%2 像素），"
                                     "画面贴合这个比例，不要加白边、水印或拼图边框。")
                            .arg(sizeW).arg(sizeH).arg(sizeDesc);
    } else if (!sizeIn.trimmed().isEmpty()) {
        // 没解析出档位（写了个「宽点的」之类）就原话丢进去，聊胜于无
        sendPrompt += QStringLiteral("\n\n【画面尺寸】%1（按这个尺寸/比例出图，不要加白边或留空）")
                            .arg(sizeIn.trimmed());
    }
    if (hasImg) {
        sendPrompt += QStringLiteral("\n\n【参考图】下面附了 %1 张参考图（%2）。这次是**改图**："
                                     "以参考图为基准，保留它的主体、构图和风格，只按上面的要求改动；"
                                     "不要无视参考图重新画一张。")
                            .arg(refUrls.size()).arg(refNames.join(QStringLiteral("、")));
    }
    if (wantN > 1) {
        sendPrompt += QStringLiteral("\n\n【出图数量】请一次输出 %1 张不同的图（同一要求下的不同方案/构图），"
                                     "每张都要完整出图，不要拼成一张九宫格或多余的分镜。").arg(wantN);
    }

    // 请求体按 variant 组装，失败可以降级重试：
    //   bit1 = 去掉 size/width/height（个别接口把它当非法参数）
    //   bit2 = image_url 用字符串而不是 {url:...}（少数网关只认这种）
    //   bit4 = 去掉 n（个别接口不认张数字段，靠提示词那边仍会尽量出多张）
    const auto buildBody = [&](int variant) {
        QJsonObject b;
        b[QStringLiteral("model")]  = model;
        b[QStringLiteral("stream")] = false;
        if (wantN > 1 && !(variant & 4))
            b[QStringLiteral("n")] = wantN;
        if (hasSize && !(variant & 1)) {
            b[QStringLiteral("size")]   = QStringLiteral("%1x%2").arg(sizeW).arg(sizeH);
            b[QStringLiteral("width")]  = sizeW;    // 有些接口用 width/height 而不是 size
            b[QStringLiteral("height")] = sizeH;
        }
        QJsonObject msg;
        msg[QStringLiteral("role")] = QStringLiteral("user");
        if (hasImg) {
            QJsonArray parts;
            QJsonObject tp;
            tp[QStringLiteral("type")] = QStringLiteral("text");
            tp[QStringLiteral("text")] = sendPrompt;
            parts.append(tp);
            for (const QString &url : std::as_const(refUrls)) {
                QJsonObject io;
                io[QStringLiteral("type")] = QStringLiteral("image_url");
                if (variant & 2) {
                    io[QStringLiteral("image_url")] = url;
                } else {
                    QJsonObject iu;
                    iu[QStringLiteral("url")] = url;
                    io[QStringLiteral("image_url")] = iu;
                }
                parts.append(io);
            }
            msg[QStringLiteral("content")] = parts;
        } else {
            msg[QStringLiteral("content")] = sendPrompt;
        }
        QJsonArray msgs;
        msgs.append(msg);
        b[QStringLiteral("messages")] = msgs;
        return b;
    };

    QString errText;
    QJsonObject resp;
    bool got = false;
    QString okIfaceUrl;      // 成功那个接口的 URL：图片给相对路径时靠它拼 origin
    QString okIfaceKey;      // 成功那个 key：图片 URL 挂在中转自己的域名上时，下载也要带
    // size/width/height 不是 chat/completions 的标准字段，个别直连接口会拿它当非法参数报错；
    // image_url 有的网关只认字符串、不认 {url:...}。碰到对应的报错就降级重试一次。
    const auto looksLikeSizeReject = [](const QString &msg) {
        const QString s = msg.toLower();
        return s.contains(QStringLiteral("size")) || s.contains(QStringLiteral("unrecognized"))
            || s.contains(QStringLiteral("unknown")) || s.contains(QStringLiteral("unsupported"))
            || s.contains(QStringLiteral("extra")) || s.contains(QStringLiteral("参数"));
    };
    const auto looksLikeImgReject = [](const QString &msg) {
        const QString s = msg.toLower();
        return s.contains(QStringLiteral("image")) || s.contains(QStringLiteral("multimodal"))
            || s.contains(QStringLiteral("invalid"));
    };
    // n 字段被拒：报错里带 n（单字母/引号包着 'n'）且有 unrecognized/unknown/invalid 之类
    const auto looksLikeNReject = [](const QString &msg) {
        const QString s = msg.toLower();
        if (!(s.contains(QStringLiteral("unrecognized")) || s.contains(QStringLiteral("unknown"))
              || s.contains(QStringLiteral("unsupported")) || s.contains(QStringLiteral("invalid"))
              || s.contains(QStringLiteral("extra")) || s.contains(QStringLiteral("参数"))))
            return false;
        static const QRegularExpression rxn(QStringLiteral("(^|[^a-z_])n([^a-z_]|$)"));
        return rxn.match(s).hasMatch();
    };
    for (int ifIdx : std::as_const(ifaces)) {
        if (ifIdx < 0 || ifIdx >= ai_ui->globalInterfaces.size()) continue;
        const auto &iface = ai_ui->globalInterfaces[ifIdx];
        for (const auto &k : iface.keys) {
            int variant = 0;
            for (;;) {
                const QByteArray raw = postWaitUi(iface.url, k.key, buildBody(variant), 180000);
                if (qxzd) return QStringLiteral("错误：用户中断了");
                if (m_drawCancel)
                    return QStringLiteral("已取消等待画图（请求还在后台跑，出来的图不会保存）。");
                if (raw.isEmpty()) {
                    // 空正文 = 网络层就没通（超时 / 被墙 / 网关掐断），带上域名好判断是哪个接口
                    errText = QStringLiteral("接口没有返回任何内容（%1）：网络不通、超时，或被网关断开")
                                  .arg(QUrl(iface.url).host());
                    break;
                }
                QJsonParseError pe;
                const QJsonDocument d = QJsonDocument::fromJson(raw, &pe);
                if (pe.error != QJsonParseError::NoError) {
                    // 网关错误页 / 反代 502 常是 HTML，原文留着（后面统一截 256）才好定位
                    errText = QStringLiteral("返回不是 JSON（%1）：%2")
                                  .arg(QUrl(iface.url).host(), QString::fromUtf8(raw));
                    break;
                }
                if (!d.isObject()) {
                    // 合法 JSON 但不是对象（数组 / 裸字符串）：不是能抠图的结构，原文交回去
                    errText = QStringLiteral("返回结构不对（%1）：%2")
                                  .arg(QUrl(iface.url).host(), QString::fromUtf8(raw));
                    break;
                }
                resp = d.object();
                if (resp.contains(QStringLiteral("error"))) {
                    const QJsonValue ev = resp.value(QStringLiteral("error"));
                    errText = ev.toObject().value(QStringLiteral("message")).toString();
                    // 有些网关整段错误就一个字符串，或者压根没 message 字段（只有 code/type）
                    if (errText.isEmpty())
                        errText = ev.isString() ? ev.toString()
                                                : QString::fromUtf8(QJsonDocument(resp).toJson(QJsonDocument::Compact));
                    if (errText.isEmpty()) errText = QStringLiteral("接口报错（没有给出信息）");
                    if (hasSize && !(variant & 1) && looksLikeSizeReject(errText)) {
                        variant |= 1;
                        continue;
                    }
                    if (hasImg && !(variant & 2) && looksLikeImgReject(errText)) {
                        variant |= 2;
                        continue;
                    }
                    if (wantN > 1 && !(variant & 4) && looksLikeNReject(errText)) {
                        variant |= 4;
                        continue;
                    }
                    break;
                }
                got = true;
                okIfaceUrl = iface.url;
                okIfaceKey = k.key;
                break;
            }
            if (got) break;
        }
        if (got) break;
    }
    if (!got) {
        // 把接口的原始返回（截 256）交回去，比一句「画图失败」有用得多：
        // 内容审核会直接给一句中文理由，模型不支持出图会回「我是文本模型」，
        // key 没这个模型权限会回 401 的 message —— AI 看得到才有得改。
        return QStringLiteral("错误：画图失败（模型「%1」）：%2")
            .arg(model, errText.isEmpty() ? QStringLiteral("接口没有返回任何信息")
                                          : drawErrBrief(errText));
    }

    // ── 从返回里抠图片：① chat content 里的 data:image base64 / http 链接（可能多张）
    //                    ② 直出格式 data[] 的每一项（b64_json / url；n>1 时本来就会有多项）
    // 一次回多张时全部收下来按顺序落盘，别只拿第一张
    struct ImgSrc {
        QByteArray bytes;
        QString    url;
    };
    QVector<ImgSrc> srcs;
    QString rawText;

    // 各种回法统一归一：有的模型回 data:image/...;base64,... 也有的直接给裸 base64，
    // 有的走 data[].b64_json，有的在 message.images / content parts / 顶层 images 里，
    // 字段名也五花八门（image_url、url、source.data、b64_json、base64、data…）
    const auto decodeB64ToSrc = [&srcs](QString s) -> bool {
        s.remove('\n'); s.remove('\r'); s.remove(' '); s.remove('\t');
        if (s.isEmpty()) return false;
        const QByteArray b = QByteArray::fromBase64(s.toLatin1());
        if (b.isEmpty()) return false;
        srcs.append({ b, QString() });
        return true;
    };
    std::function<bool(const QJsonValue &)> addImgVal;
    addImgVal = [&](const QJsonValue &v) -> bool {
        if (v.isString()) {
            const QString s = v.toString().trimmed();
            if (s.isEmpty()) return false;
            if (s.startsWith(QLatin1String("data:image"), Qt::CaseInsensitive)) {
                const int comma = s.indexOf(QLatin1Char(','));
                return comma > 0 && decodeB64ToSrc(s.mid(comma + 1));
            }
            if (s.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
                || s.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
                || s.startsWith(QLatin1Char('/'))) {
                srcs.append({ QByteArray(), s });
                return true;
            }
            // 裸 base64：没 data: 前缀，也没有换行之外的杂物；太短的不当图（普通文本）
            if (s.size() >= 200) {
                static const QRegularExpression rxBare(QStringLiteral("^[A-Za-z0-9+/=\\s]+$"));
                if (rxBare.match(s).hasMatch()) return decodeB64ToSrc(s);
            }
            return false;
        }
        if (v.isObject()) {
            const QJsonObject o = v.toObject();
            const QString ty = o.value(QStringLiteral("type")).toString().toLower();
            if (ty == QLatin1String("text") || ty == QLatin1String("input_text")
                || ty == QLatin1String("output_text"))
                return false;
            // image_url 可能是字符串 / {url:...} / {data, media_type}
            const QJsonValue iu = o.value(QStringLiteral("image_url"));
            if (!iu.isUndefined() && addImgVal(iu)) return true;
            // Anthropic / Gemini 风格：source: {type:"base64", media_type, data}
            const QJsonObject so = o.value(QStringLiteral("source")).toObject();
            if (!so.isEmpty()) {
                const QJsonValue sd = so.value(QStringLiteral("data"));
                if (!sd.isUndefined() && addImgVal(sd)) return true;
            }
            static const QStringList keys = {
                QStringLiteral("b64_json"), QStringLiteral("b64"), QStringLiteral("base64"),
                QStringLiteral("image_base64"), QStringLiteral("image"), QStringLiteral("data"),
                QStringLiteral("url") };
            for (const QString &k : keys) {
                const QJsonValue vv = o.value(k);
                if (vv.isString() && !vv.toString().trimmed().isEmpty()) {
                    if (addImgVal(vv)) return true;
                }
            }
        }
        return false;
    };

    const QJsonArray choices = resp.value(QStringLiteral("choices")).toArray();
    if (!choices.isEmpty()) {
        const QJsonObject msgObj = choices.first().toObject()
                                       .value(QStringLiteral("message")).toObject();
        const QJsonValue cv = msgObj.value(QStringLiteral("content"));
        if (cv.isString()) {
            rawText = cv.toString();
        } else if (cv.isArray()) {
            // 多模态回法：content 是 parts 数组，text 拼回正文，图片可能在 image_url / source / data 里
            for (const QJsonValue &pv : cv.toArray()) {
                const QJsonObject po = pv.toObject();
                const QString ty = po.value(QStringLiteral("type")).toString().toLower();
                const QString pt = po.value(QStringLiteral("text")).toString();
                if (!pt.isEmpty() && ty != QLatin1String("image") && ty != QLatin1String("image_url")) {
                    rawText += pt;
                    continue;
                }
                addImgVal(pv);
            }
        }
        // OpenRouter 等把图放 message.images 数组里（元素同 parts：image_url.url 或字符串）
        const QJsonArray msgImgs = msgObj.value(QStringLiteral("images")).toArray();
        for (const QJsonValue &iv : msgImgs) addImgVal(iv);
    }
    // 顶层 images（个别中转直出）
    const QJsonArray topImgs = resp.value(QStringLiteral("images")).toArray();
    for (const QJsonValue &iv : topImgs) addImgVal(iv);

    static const QRegularExpression rxB64(
        QStringLiteral("data:image/([A-Za-z0-9.+-]+);base64,([A-Za-z0-9+/=\\s]+)"));
    for (auto it = rxB64.globalMatch(rawText); it.hasNext(); ) {
        QRegularExpressionMatch m = it.next();
        const QByteArray b = QByteArray::fromBase64(m.captured(2).remove('\n').remove('\r')
                                                    .remove(' ').toLatin1());
        if (!b.isEmpty()) srcs.append({ b, QString() });
    }
    if (srcs.isEmpty()) {
        static const QRegularExpression rxMd(
            QStringLiteral("!\\[[^\\]]*\\]\\((https?://[^)\\s]+)\\)"));
        for (auto it = rxMd.globalMatch(rawText); it.hasNext(); ) {
            QRegularExpressionMatch mm = it.next();
            srcs.append({ QByteArray(), mm.captured(1) });
        }
    }
    if (srcs.isEmpty()) {
        const QJsonArray dataArr = resp.value(QStringLiteral("data")).toArray();
        for (const QJsonValue &dv : dataArr) addImgVal(dv);
    }

    // 要下载的链接逐个拉（data URI 就地解、/ 开头按成功接口 origin 补全、
    // 匿名拿 401/403 的用成功的那个 key 带 Bearer 再试一次）；个别失败不影响其它张
    QString fetchErr;
    QString firstFailUrl, firstFailErr;
    bool    hasFail = false;
    int     failCount = 0;
    for (ImgSrc &is : srcs) {
        if (!is.bytes.isEmpty()) continue;
        QString imgUrl = is.url;
        if (imgUrl.startsWith(QLatin1String("data:image"), Qt::CaseInsensitive)) {
            const int comma = imgUrl.indexOf(QLatin1Char(','));
            if (comma > 0) is.bytes = QByteArray::fromBase64(imgUrl.mid(comma + 1).toLatin1());
            is.url.clear();
            continue;
        }
        if (imgUrl.startsWith(QLatin1Char('/')) && !okIfaceUrl.isEmpty()) {
            const QUrl base(okIfaceUrl);
            if (base.isValid() && !base.host().isEmpty()) {
                imgUrl = base.scheme() + QStringLiteral("://") + base.host()
                         + (base.port() > 0 ? QStringLiteral(":%1").arg(base.port()) : QString())
                         + imgUrl;
            }
        }
        const QString shown = drawErrBrief(imgUrl, 160);
        QByteArray b = fetchImageBytes(imgUrl, &fetchErr, 60000);
        // 有些中转把图放在自己的域名下（/files/xxx.png），下载同样要鉴权 ——
        // 匿名拿就是 401/403/空 body，看起来像"链接坏了"。用成功的那个 key 再试一次。
        if (b.isEmpty() && !okIfaceKey.isEmpty()
            && (fetchErr.contains(QStringLiteral("401")) || fetchErr.contains(QStringLiteral("403"))
                || fetchErr.contains(QStringLiteral("没收到响应"))
                || fetchErr.contains(QStringLiteral("等待超时")))) {
            QHash<QString, QString> h;
            h.insert(QStringLiteral("Authorization"), QStringLiteral("Bearer ") + okIfaceKey);
            QString e2;
            b = fetchImageBytes(imgUrl, &e2, 60000, h);
            if (!b.isEmpty()) fetchErr.clear();
            else fetchErr += QStringLiteral("；带 key 重试也失败：") + e2;
        }
        if (b.isEmpty()) {
            ++failCount;
            if (!hasFail) { hasFail = true; firstFailUrl = shown; firstFailErr = fetchErr; }
            continue;
        }
        is.bytes = b;
    }

    // 200 但返回错误页/登录页：不算图片，别原样存成 .png 再报成功
    QVector<QByteArray> imgs;
    for (const ImgSrc &is : srcs)
        if (!is.bytes.isEmpty() && looksLikeImageBytes(is.bytes)) imgs.append(is.bytes);

    if (imgs.isEmpty()) {
        if (hasFail) {
            return QStringLiteral("错误：图片链接下载失败（%1）：%2\n"
                                  "（这是接口返回的图地址，本机拉不下来。已经试过多连接分段、断点续传和 "
                                  "HTTP/1.1：如果是「只收到 X / 共 Y」就是线路太慢，可以让用户直接打开链接保存；"
                                  "如果是 403/404/HTML 页面，才是防盗链或链接失效。"
                                  "无论如何，把链接原样发给用户，他那边用浏览器通常能打开）")
                .arg(firstFailUrl, firstFailErr);
        }
        if (!srcs.isEmpty()) {
            QString head = QString::fromUtf8(srcs.first().bytes.left(512));
            if (head.trimmed().isEmpty()) head = QStringLiteral("（不是文本，也不是已知图片格式）");
            return QStringLiteral("错误：链接返回的不是图片：%1\n"
                                  "（多半是防盗链 / 登录页 / 403 页面，不是真正的图片数据）")
                .arg(drawErrBrief(head, 200));
        }
        QString hint = drawErrBrief(rawText);
        if (hint.isEmpty())
            hint = drawErrBrief(QString::fromUtf8(QJsonDocument(resp).toJson(QJsonDocument::Compact)));
        return QStringLiteral("错误：模型「%1」没返回图片。实际返回：%2\n"
                              "（如果这是纯文本模型，请在左栏「画图」里换成真正的绘图模型）")
            .arg(model, hint);
    }

    // 目标路径：用户给了文件名就用，没有再按时间起名；扩展名以真实格式为准
    QString baseRel = QDir::fromNativeSeparators(fileNameIn.trimmed());
    if (baseRel.isEmpty())
        baseRel = QStringLiteral("assets/draw_%1").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    static const QStringList exts = { QStringLiteral(".png"), QStringLiteral(".jpg"),
                                      QStringLiteral(".jpeg"), QStringLiteral(".webp"),
                                      QStringLiteral(".gif") };
    for (const QString &e : exts)
        if (baseRel.endsWith(e, Qt::CaseInsensitive)) { baseRel.chop(e.size()); break; }
    const QString wantExt = QFileInfo(fileNameIn.trimmed()).suffix().toLower();
    const bool wantPng = wantExt.isEmpty() || wantExt == QLatin1String("png");

    QStringList lines;
    for (int i = 0; i < imgs.size(); ++i) {
        QByteArray imgBytes = imgs.at(i);

        // 按魔数定扩展名，别信模型说的格式
        QString ext = QStringLiteral("png");
        if (imgBytes.startsWith(QByteArray("\xFF\xD8\xFF")))                          ext = QStringLiteral("jpg");
        else if (imgBytes.startsWith("GIF8"))                                          ext = QStringLiteral("gif");
        else if (imgBytes.size() > 12 && imgBytes.startsWith("RIFF")
                 && imgBytes.mid(8, 4) == "WEBP")                                      ext = QStringLiteral("webp");

        // 有的中转/模型会把图压成 webp 回（字节头 RIFF/WEBP），哪怕要的是 png；别人家拿到的都是 png，
        // 而且运行时万一缺 qwebp 插件，QPixmap 读 webp 会报「读不到这张图」。要 png（没指定或 .png）
        // 就转回 png 再落盘，别让文件名 / 格式跟着服务商跑。
        if (ext == QLatin1String("webp") && wantPng) {
            const QImage conv = QImage::fromData(imgBytes);
            if (!conv.isNull()) {
                QByteArray png;
                QBuffer pbuf(&png);
                if (pbuf.open(QIODevice::WriteOnly) && conv.save(&pbuf, "PNG")) {
                    imgBytes = png;
                    ext = QStringLiteral("png");
                }
            }
        }

        // 多张时第一张用原名，后面的加 _2 _3 … 别互相覆盖
        QString rel = baseRel;
        if (i > 0) rel += QStringLiteral("_%1").arg(i + 1);
        rel += QLatin1Char('.') + ext;

        const QString full = QDir(outDir).filePath(rel);
        QDir().mkpath(QFileInfo(full).absolutePath());
        QFile f(full);
        if (!f.open(QIODevice::WriteOnly)) return QStringLiteral("错误：写图片失败（%1）").arg(f.errorString());
        const qint64 wroteImg = f.write(imgBytes);
        f.flush();
        f.close();
        if (wroteImg != imgBytes.size())
            return QStringLiteral("错误：图片只写入 %1/%2 字节（%3），文件不完整，重画一次")
                       .arg(wroteImg).arg(imgBytes.size()).arg(full);

        // 只读文件头拿宽高：8K 的图整张解码好几秒，只为拼一句「，7680x4320」不值
        const QSize isz = QImageReader(full).size();
        const bool imgOk = isz.isValid() && isz.width() > 0 && isz.height() > 0;
        const QString sizeTxt = imgOk ? QStringLiteral("，%1x%2").arg(isz.width()).arg(isz.height())
                                      : QString();
        // 这类绘图模型只吃「比例」，像素数只能算建议 —— 所以只核对宽高比，别拿像素差吓唬自己
        QString reqTxt;
        if (hasSize) {
            const double want = double(sizeW) / double(sizeH);
            const double gotR = imgOk ? double(isz.width()) / double(isz.height()) : 0.0;
            const bool off = gotR > 0.0 && qAbs(gotR - want) / want > 0.10;
            reqTxt = off
                ? QStringLiteral("；⚠ 要 %1 的比例，实际出来是 %2x%3，比例差得多"
                                 "（把「%4」写进提示词再画一次，或换个支持该比例的模型）")
                      .arg(sizeDesc).arg(isz.width()).arg(isz.height()).arg(sizeDesc)
                : QStringLiteral("；比例 %1 已对上").arg(sizeDesc);
        }
        if (hasImg)
            reqTxt += QStringLiteral("；改图参考 %1 张").arg(refUrls.size());

        lines << QStringLiteral("已生成图片：%1（%2 KB%3，模型 %4%5）")
                     .arg(rel).arg(imgBytes.size() / 1024).arg(sizeTxt, model, reqTxt);
    }

    if (lines.size() == 1 && failCount == 0) return lines.first();
    QString out = QStringLiteral("已生成图片（共 %1 张）：\n").arg(imgs.size()) + lines.join(QLatin1Char('\n'));
    if (failCount > 0)
        out += QStringLiteral("\n（另有 %1 张没下载下来：%2，链接可直接发给用户）")
                   .arg(failCount).arg(firstFailUrl);
    return out;
}

// 等「被扣下的插件消息」—— **GUI 线程版**。
// toolGateWait 是给工作线程用的阻塞等待；这里是 AI 生成插件页的对话线程（GUI 线程），
// 真阻塞会把事件循环卡死：JS 插件的回包要从 node 进程的 socket 读、32 位要等共享内存桥回吐，
// 全都得靠事件循环跑起来才到得了 —— 所以这里只能「短等待 + 转一圈事件循环」。
// 判据和 toolGateWait 一致：拿到第一条后再静默 quietMs 认为它说完了，总时长上限 waitMs。
static QStringList waitGateUi(int token, int waitMs, int quietMs)
{
    QStringList last;
    qint64 lastChange = QDateTime::currentMSecsSinceEpoch();
    const qint64 start = lastChange;
    for (;;) {
        // 单次最多睡 40ms 就返回**当前全部正文**（到点 / 静默都会返回快照，不清空）
        const QStringList now = toolGateWait(token, 40, quietMs);
        const qint64 t = QDateTime::currentMSecsSinceEpoch();
        if (now.size() != last.size()) { last = now; lastChange = t; }        // 又扣到新的
        else if (!now.isEmpty() && t - lastChange >= quietMs) return now;     // 安静够久 = 说完了
        if (t - start >= waitMs) return last;                                 // 到点收工
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
}

// ================= AI 工作台：工具用的小工具函数 =================
// 这几件事以前要么做不到，要么得让模型自己拼一长串 python：
//   1) 在插件目录里跑一段代码（print + traceback 一起回，堆栈行号跟你给的代码对齐）
//   2) 读框架事件日志 + 插件运行时日志（read_log 的两个数据源）
//   3) 报「命中了哪条指令」时用的匹配方式中文名

// 字符串 → base64（放 python 代码里当参数用：换行、引号、中文都不会把代码拼坏）
static QString aiB64(const QString &s)
{
    return QString::fromLatin1(s.toUtf8().toBase64());
}

static QString matchTypeCn(int t)
{
    switch (t) {
    case 0: return QStringLiteral("等于");
    case 1: return QStringLiteral("开头是");
    case 2: return QStringLiteral("结尾是");
    case 3: return QStringLiteral("包含");
    case 4: return QStringLiteral("正则");
    case 5: return QStringLiteral("事件");
    }
    return QStringLiteral("未知(%1)").arg(t);
}

// 在 workDir 里跑一段 python：
//   · print 和 traceback 都进同一路输出（顺序不乱：先 print 的，后堆栈）
//   · 堆栈带行号（对应你给的代码），不用再猜「是哪一行」
//   · 先把 workDir 塞进 sys.path，并造一个名为 plugin 的包（= 插件目录）：
//     插件里写 `from . import db` 的模块，这里能用 `from plugin import db`；
//     插件根目录有 __init__.py 就按包正常导入，没有就造个空的包壳（子模块照样能 import）
//   · ev 非空时注入 msg / api（跑定时任务代码要它们）
//   · 注入 plugin_path(p)：相对路径按插件目录拼绝对路径
// ⚠ **不动进程 cwd**（曾经 chdir 到插件目录再切回，已撤销）：
//   cwd 是进程级全局状态，run_python 只是「试跑一段」，而别的插件/定时任务线程
//   可能正在同一进程里跑 open("x.db") —— 一 chdir 就会把别人的相对路径带跑偏。
//   要写插件目录里的文件，用 plugin_path("data/x.json") 或 _ai_work 自己拼。

// 造「假消息」时用的 appid：必须是**真实且在线**的 bot。
// 以前写死 10020001 —— 插件的 api.add_timer(...) 会在 API 入口过一道「bot 在线检查」，
// 假 appid 直接被拦成 {"msg":"bot不在线"}，定时器根本登记不上（用户实测）。
// 一个在线的都没有（还没登录）时退回 10020001：那种情况下插件里大部分 API 本来也调不通，
// 但规则匹配、算分这类纯逻辑照样能测。
static int pickOnlineAppid()
{
    for (const auto &a : std::as_const(m_accounts)) {
        if (a && a->appid_int > 0 && a->online) return a->appid_int;
    }
    return 10020001;
}

static QString pyRunIn(const QString &code, const QString &workDir,
                       MessageEvent *ev, bool *okOut = nullptr)
{
    if (okOut) *okOut = true;

    py::gil_scoped_acquire gil;
    py::object sys, oldOut, oldErr, buf;
    try {
        sys    = py::module_::import("sys");
        oldOut = sys.attr("stdout");
        oldErr = sys.attr("stderr");
        buf    = py::module_::import("io").attr("StringIO")();
        sys.attr("stdout") = buf;
        sys.attr("stderr") = buf;          // traceback 也进同一路，顺序才是对的

        py::dict g;
        g.attr("update")(py::module_::import("qq_api").attr("__dict__"));
        g["__builtins__"] = py::module_::import("builtins");
        if (ev) {
            g["msg"] = py::cast(*ev);
            g["api"] = py::module_::import("qiancao_sdk").attr("QQApi")(g_keyuuid);
        }

        g["_ai_work"] = py::str(workDir.toStdString());   // 空串也设：plugin_path 无条件存在
        if (!workDir.isEmpty()) {
            // 插件里常见的 os.path.dirname(os.path.abspath(__file__)) 在这种「临时跑一段」里没有 __file__，
            // 补一个指向插件目录的假路径，免得它 NameError
            g["__file__"] = py::str(QDir(workDir).filePath(QStringLiteral("__ai_test__.py")).toStdString());
        }
        py::exec(R"PY(
import sys, os, types
_w = globals().get("_ai_work") or ""
# 相对路径 → 插件目录下的绝对路径（cwd 是进程级的，这里故意不动它）
def plugin_path(p=""):
    p = str(p or "")
    if not _w or os.path.isabs(p):
        return p
    return os.path.join(_w, p)
globals()["plugin_path"] = plugin_path
# Windows：AI 代码里 subprocess.run(...) 起的控制台程序（ffmpeg.exe、cmd、py…）默认会
# 各自弹一个黑框（本进程是 GUI 子系统，没有控制台可继承）—— 一次循环几十个文件 = 满屏黑框乱闪。
# 这里给 subprocess.Popen 的 creationflags 补上 CREATE_NO_WINDOW（只影响新起的子进程，
# 不改 stdin/stdout 管道，也不影响已有进程）；代码自己传了 creationflags 的尊重原值。
if os.name == "nt":
    try:
        import subprocess as _sp
        if not getattr(_sp.Popen, "_qc_no_window", False):
            _orig_popen_init = _sp.Popen.__init__
            def _popen_no_window(self, *a, **kw):
                if "creationflags" not in kw:
                    kw["creationflags"] = getattr(_sp, "CREATE_NO_WINDOW", 0x08000000)
                return _orig_popen_init(self, *a, **kw)
            _sp.Popen.__init__ = _popen_no_window
            _sp.Popen._qc_no_window = True
    except Exception:
        pass
if _w and os.path.isdir(_w):
    if _w not in sys.path:
        sys.path.insert(0, _w)
    if "plugin" not in sys.modules:
        _init = os.path.join(_w, "__init__.py")
        try:
            if os.path.isfile(_init):
                import importlib.util
                _spec = importlib.util.spec_from_file_location("plugin", _init, submodule_search_locations=[_w])
                _m = importlib.util.module_from_spec(_spec)
                sys.modules["plugin"] = _m
                try:
                    _spec.loader.exec_module(_m)
                except Exception:
                    pass
            else:
                _m = types.ModuleType("plugin")
                _m.__path__ = [_w]
                _m.__file__ = os.path.join(_w, "__init__.py")
                sys.modules["plugin"] = _m
        except Exception:
            pass
)PY", g);

        try {
            py::exec(py::str(code.toStdString()), g);
        } catch (py::error_already_set &e) {
            if (okOut) *okOut = false;
            buf.attr("write")(py::str(e.what()));   // what() 已经是带行号的完整堆栈
        }

        sys.attr("stdout") = oldOut;
        sys.attr("stderr") = oldErr;
        return QString::fromStdString(py::str(buf.attr("getvalue")()).cast<std::string>());
    } catch (const std::exception &e) {
        try {
            if (oldOut && !oldOut.is_none()) sys.attr("stdout") = oldOut;
            if (oldErr && !oldErr.is_none()) sys.attr("stderr") = oldErr;
        } catch (...) {}
        if (okOut) *okOut = false;
        return QStringLiteral("运行环境出错（不是你的代码问题）：") + QString::fromUtf8(e.what());
    }
}

// 框架事件日志（事件日志页那一份）：AppendEventLog 全写进 g_logdb[0] 的 "0"/"0" 会话。
// 插件载入失败、Python 报错、发送失败都在里面 —— read_log 的 p1 源。
static QString aiEventLogTail(const QString &kw, int maxLines, int *totalOut)
{
    if (totalOut) *totalOut = 0;
    if (maxLines <= 0) maxLines = 80;
    if (!g_logdb[0]) return QString();

    const QList<Message> msgs = g_logdb[0]->getRecentLogs(QStringLiteral("0"), QStringLiteral("0"),
                                                         0x7FFFFFFF, qMax(maxLines * 4, 200));
    QStringList lines;
    for (const Message &m : msgs) {
        QString one = m.msg;
        one.replace(QStringLiteral("\r\n"), QStringLiteral(" | "));
        one.replace(QLatin1Char('\n'), QLatin1Char('|'));
        const QString t = m.timestamp.isEmpty() ? QString() : QStringLiteral("[%1] ").arg(m.timestamp);
        lines << t + one;
    }
    if (totalOut) *totalOut = lines.size();

    const QString k = kw.trimmed();
    if (!k.isEmpty()) {
        QStringList hit;
        for (const QString &ln : std::as_const(lines))
            if (ln.contains(k, Qt::CaseInsensitive)) hit << ln;
        if (totalOut) *totalOut = hit.size();
        lines = hit;
    }
    return lines.mid(qMax(0, lines.size() - maxLines)).join(QLatin1Char('\n'));
}

// py::object 上的函数名（拿不到就给空）
static QString pyObjName(const py::object &fn)
{
    try {
        if (fn && py::hasattr(fn, "__name__"))
            return QString::fromStdString(py::str(fn.attr("__name__")).cast<std::string>());
    } catch (const std::exception &) {
        PyErr_Clear();
    }
    return QString();
}

// 「这个插件登记了哪些指令」—— LoadPlugin 自检报告用（含处理函数名 / 地址）
static QStringList pluginRuleLines(const PluginInfo &p)
{
    QStringList out;
    py::gil_scoped_acquire gil;
    if (p.type == 0) {
        for (const Rule &r : std::as_const(p.python.rules))
            out << QStringLiteral("  %1「%2」→ %3")
                       .arg(matchTypeCn(static_cast<int>(r.type)), r.key,
                            pyObjName(r.function));
    } else if (p.type == 3) {
        for (const Rule_js &r : std::as_const(p.js.rules))
            out << QStringLiteral("  %1「%2」→ %3")
                       .arg(matchTypeCn(static_cast<int>(r.type)), r.key, r.fun);
    } else {
        for (const Rule_Dll &r : std::as_const(p.DLL.rules))
            out << QStringLiteral("  %1「%2」→ 0x%3")
                       .arg(matchTypeCn(static_cast<int>(r.type)), r.key,
                            QString::number(r.fun, 16));
    }
    return out;
}

QString AppWindow::tools_fun(const QString &tool_name, const QString &args, const QString &model)
{
    // 1. 解析参数
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(args.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError) {
        return "错误：工具参数解析失败，JSON 格式不正确。";
    }
    QJsonObject obj = normalizeToolArgs(tool_name, doc.object());   // 语义键 → p1/p2…

    // 2. 确保工作目录有效（定时/问答管理不依赖插件目录）
    const bool noDirNeeded = (tool_name == QLatin1String("manage_timer")
                              || tool_name == QLatin1String("manage_qa")
                              || tool_name == QLatin1String("get_doc"));
    if (m_dir.isEmpty() && !noDirNeeded) {
        return "错误：当前未打开任何文件夹，无法执行文件操作或命令。";
    }

    QString result;
    // 每次工具调用前先清掉上一轮的行级改动，免得串到别的标签上
    m_diffHtml.clear();
    m_diffStat.clear();

    if (tool_name == "get_doc") {
        // ---------- 按需文档：系统提示只留索引，详细提示词按 p1 在这里返回 ----------
        return getDocText(obj.value(QStringLiteral("p1")).toVariant().toString());
    } else if (tool_name == "write_note") {
        // ---------- 工作笔记 / 日志：清空上下文后靠它接上进度 ----------
        const QString content = obj["p1"].toString().trimmed();
        const QString mode = obj["p2"].toString().trimmed().toLower();

        const QString path = aiNoteFile(m_dir);

        if (mode == QLatin1String("clear") || mode == QStringLiteral("清空")) {
            if (!QFileInfo::exists(path)) return "本来就没有笔记。";
            if (!QFile::remove(path)) return "错误：笔记删不掉，检查一下文件是不是被占用了。";
            return "笔记已清空。";
        }
        if (content.isEmpty())
            return "错误：笔记内容不能为空 (p1)。一行一条，建议以 - 开头。";

        const bool replace = (mode == QLatin1String("replace") || mode == QLatin1String("rewrite")
                              || mode == QStringLiteral("覆盖"));
        const QString old = replace ? QString() : readAllTextUtf8(path);

        QString body = content;
        if (!replace) {
            QString head = old;
            while (head.endsWith(QLatin1Char('\n')) || head.endsWith(QLatin1Char('\r'))) head.chop(1);
            if (head.trimmed().isEmpty())
                body = QStringLiteral("# AI 工作笔记\n\n") + body;
            else
                body = head + QStringLiteral("\n\n") + body;
        }
        if (!body.endsWith('\n')) body += QLatin1Char('\n');

        QDir().mkpath(QFileInfo(path).absolutePath());
        QString nerr;
        qint64 nwrote = 0;
        if (!writeTextFileChecked(path, body, false, &nerr, &nwrote))
            return "错误：笔记写不进去：" + nerr;

        result = QStringLiteral("%1 AI笔记.md（共 %2 行 / %3 字符）。\n"
                                "这段笔记每轮都会自动带进系统提示，清空上下文也还在，"
                                "所以别写过程流水账，只留：已确认的需求、接口/数据结构约定、踩过的坑、下一步。\n"
                                "笔记越长每轮越贵，攒多了用 p2=replace 整份重写，把没用的删掉。")
                     .arg(replace ? QStringLiteral("已覆盖") : QStringLiteral("已追加到"))
                     .arg(body.count('\n'))
                     .arg(body.size());

    } else if (tool_name == "draw_image") {
        // ---------- 画图（用左栏「画图」下拉选的模型）----------
        result = drawImageTool(obj["p1"].toString(), obj["p2"].toString(),
                               obj["p3"].toString(), obj["p4"].toString(),
                               argInt(obj, QStringLiteral("p5"), 1));

    } else if (tool_name == "list_files") {
        // ---------- 列目录（递归，可按扩展名过滤；p3=dirs 只列当层文件夹）----------
        // p1 现在可以是：插件目录下的子目录、`..`、`~`、或绝对路径（盘符开头）。
        // 以前只认 QDir(m_dir).filePath(sub)，插件目录外面一律列不出来。
        const QString sub = obj["p1"].toString().trimmed();
        // p2 扩展名过滤：支持多个（.py,json 或 "py json"），以前只能写一个
        const QString extArg = obj["p2"].toString().trimmed().toLower();
        QStringList okExts;
        for (const QString &e0 : extArg.split(QRegularExpression(QStringLiteral("[,;\\s]+")),
                                             Qt::SkipEmptyParts)) {
            QString e = e0;
            if (!e.startsWith(QLatin1Char('.'))) e.prepend(QLatin1Char('.'));
            if (!okExts.contains(e)) okExts << e;
        }
        const auto extOk = [&okExts](const QFileInfo &fi) {
            return okExts.isEmpty()
                   || okExts.contains(QLatin1Char('.') + fi.suffix().toLower());
        };
        // p3 = 模式：空 = 全部（递归）；dirs/dir/folder(s)/目录/文件夹 = 只列当层文件夹，不递归不列文件
        const QString modeArg = obj["p3"].toString().trimmed().toLower();
        const bool dirsOnly = modeArg == QStringLiteral("dirs") || modeArg == QStringLiteral("dir")
                              || modeArg.contains(QStringLiteral("folder"))
                              || modeArg.contains(QStringLiteral("目录"))
                              || modeArg.contains(QStringLiteral("文件夹"));
        int kMax = argInt(obj, QStringLiteral("p4"), 0);
        if (kMax <= 0) kMax = 1000;
        kMax = qBound(1, kMax, 2000);

        const QString rootPath = resolveToolPath(m_dir, sub);
        QDir root(rootPath);
        if (!root.exists())
            return "错误：目录不存在：" + (sub.isEmpty() ? QStringLiteral("当前插件目录") : sub);
        if (!root.isReadable())
            return "错误：目录没权限读：" + rootPath;

        QStringList lines;
        if (dirsOnly) {
            // 只列当层文件夹（.git/__pycache__ 这类照旧跳过）—— 找插件目录、看结构时省掉满屏文件
            const QFileInfoList infos = QDir(rootPath).entryInfoList(
                QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
            for (const QFileInfo &fi : infos) {
                if (lines.size() >= kMax) break;
                const QString n = fi.fileName();
                if (n == QLatin1String(".git") || n == QLatin1String("__pycache__")
                    || n == QLatin1String("node_modules") || n == QLatin1String("build")
                    || n == QLatin1String(".idea"))
                    continue;
                lines << (n + QLatin1Char('/'));
            }
            result = QStringLiteral("目录：") + root.absolutePath() + QStringLiteral("（仅文件夹）\n")
                   + (lines.isEmpty() ? QStringLiteral("（没有子文件夹）") : lines.join('\n'));
            if (lines.size() >= kMax)
                result += QStringLiteral("\n…（已列 %1 个就先打住，p1 指到更里面的目录再看）").arg(kMax);
            return result;                 // 本分支已产出最终结果
        }
        std::function<void(const QString &, int)> walk = [&](const QString &dirPath, int depth) {
            if (lines.size() >= kMax || depth > 12) return;
            const QFileInfoList infos = QDir(dirPath).entryInfoList(
                QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::DirsFirst | QDir::Name);
            for (const QFileInfo &fi : infos) {
                if (lines.size() >= kMax) return;
                if (fi.isDir()) {
                    const QString n = fi.fileName();
                    if (n == QLatin1String(".git") || n == QLatin1String("__pycache__")
                        || n == QLatin1String("node_modules") || n == QLatin1String("build")
                        || n == QLatin1String(".idea"))
                        continue;
                    walk(fi.absoluteFilePath(), depth + 1);
                } else {
                    if (!extOk(fi)) continue;
                    lines << QStringLiteral("%1  (%2 B)")
                                 .arg(root.relativeFilePath(fi.absoluteFilePath()))
                                 .arg(fi.size());

                    // py 顺手把 def/class 列出来（原来这份信息是塞在 system 里的，
                    // 那样每轮都变会把前缀缓存打穿；改成需要时由 AI 主动要）
                    if (fi.fileName().endsWith(QLatin1String(".py"), Qt::CaseInsensitive)) {
                        QFile pf(fi.absoluteFilePath());
                        if (pf.open(QIODevice::ReadOnly)) {
                            const QString content = QString::fromUtf8(pf.readAll());
                            pf.close();
                            const QStringList srcLines = content.split(QLatin1Char('\n'));
                            for (int ln = 0; ln < srcLines.size(); ++ln) {
                                QString t = srcLines.at(ln).trimmed();
                                if (t.startsWith(QLatin1String("async def "))) t = t.mid(6).trimmed();
                                bool isCls = t.startsWith(QLatin1String("class "));
                                if (!isCls && !t.startsWith(QLatin1String("def "))) continue;
                                QString nm = t.mid(isCls ? 6 : 4).trimmed();
                                for (int k = 0; k < nm.size(); ++k) {
                                    const QChar c = nm.at(k);
                                    if (c == QLatin1Char('(') || c == QLatin1Char(':') || c.isSpace()) {
                                        nm = nm.left(k);
                                        break;
                                    }
                                }
                                if (!nm.isEmpty())
                                    lines << QStringLiteral("    L%1 %2 %3")
                                                 .arg(ln + 1)
                                                 .arg(isCls ? QStringLiteral("class") : QStringLiteral("def"), nm);
                            }
                        }
                    }
                }
            }
        };
        walk(root.absolutePath(), 0);

        result = QStringLiteral("目录：") + root.absolutePath() + QLatin1Char('\n')
               + (lines.isEmpty() ? QStringLiteral("（没有匹配的文件）") : lines.join('\n'));
        if (lines.size() >= kMax)
            result += QStringLiteral("\n…（已列 %1 个就先打住，用 p2 过滤扩展名、p3=dirs 只看文件夹、或 p1 指到更里面的子目录）").arg(kMax);

    } else if (tool_name == "grep_files") {
        // ---------- 搜内容 / 搜文件名 ----------
        // p1 前缀可叠加：re: 正则、name: 按文件名、files: 只回文件、count: 每文件命中数
        QString pattern = obj["p1"].toString().trimmed();
        const QString sub    = obj["p2"].toString().trimmed();
        const QString extArg = obj["p3"].toString().trimmed().toLower();
        // p4 = 命中行上下各带几行（0~5，默认 0）。定位代码片段时省一次 read_file。
        int ctx = argInt(obj, QStringLiteral("p4"), 0);
        if (ctx < 0) ctx = 0;
        if (ctx > 5) ctx = 5;
        if (pattern.isEmpty()) return "错误：要搜索的内容不能为空 (p1)";

        bool useRegex = false, onlyFiles = false, countOnly = false, nameMode = false;
        for (int guard = 0; guard < 5; ++guard) {
            if (pattern.startsWith(QLatin1String("re:"), Qt::CaseInsensitive)) {
                useRegex = true;  pattern = pattern.mid(3);
            } else if (pattern.startsWith(QLatin1String("name:"), Qt::CaseInsensitive)) {
                nameMode = true;  pattern = pattern.mid(5);
            } else if (pattern.startsWith(QLatin1String("files:"), Qt::CaseInsensitive)) {
                onlyFiles = true; pattern = pattern.mid(6);
            } else if (pattern.startsWith(QLatin1String("count:"), Qt::CaseInsensitive)) {
                countOnly = true; pattern = pattern.mid(6);
            } else break;
            pattern = pattern.trimmed();
        }
        if (pattern.isEmpty()) return "错误：要搜索的内容不能为空 (p1)";

        // 扩展名过滤（p3）：".py" / "py,json"
        QStringList okExts;
        for (const QString &e0 : extArg.split(QRegularExpression(QStringLiteral("[,;\\s]+")),
                                             Qt::SkipEmptyParts)) {
            QString e = e0;
            if (!e.startsWith(QLatin1Char('.'))) e.prepend(QLatin1Char('.'));
            if (!okExts.contains(e)) okExts << e;
        }
        const auto extOk = [&okExts](const QFileInfo &fi) {
            return okExts.isEmpty() || okExts.contains(QLatin1Char('.') + fi.suffix().toLower());
        };

        // 文件名匹配：带 * / ? 按通配符，否则按「包含」；也允许匹配相对路径
        QRegularExpression nameRe;
        if (nameMode) {
            const bool wild = pattern.contains(QLatin1Char('*')) || pattern.contains(QLatin1Char('?'));
            nameRe.setPatternOptions(QRegularExpression::CaseInsensitiveOption);
            nameRe.setPattern(wild ? QRegularExpression::wildcardToRegularExpression(pattern)
                                   : QRegularExpression::escape(pattern));
            if (!nameRe.isValid()) return "错误：文件名通配写法不对：" + nameRe.errorString();
        }

        QRegularExpression re;
        if (useRegex && !nameMode) {
            re.setPattern(pattern);
            re.setPatternOptions(QRegularExpression::CaseInsensitiveOption);
            if (!re.isValid()) return "错误：正则写法不对：" + re.errorString();
        }

        QDir root;
        QString onlyFile;                 // 非空 = p2 给的是一个具体文件，只搜它
        {
            const QString subAbs = resolveToolPath(m_dir, sub);
            const QFileInfo subFi(subAbs);
            if (subFi.exists() && subFi.isFile()) {
                onlyFile = subFi.canonicalFilePath();
                if (onlyFile.isEmpty()) onlyFile = QDir::cleanPath(subFi.absoluteFilePath());
                root = QDir(subFi.absolutePath());
            } else {
                root = QDir(subAbs);
            }
        }
        if (!root.exists())
            return "错误：目录不存在：" + (sub.isEmpty() ? QStringLiteral("当前插件目录") : sub);

        const int kMax = (onlyFiles || countOnly) ? 400 : 120;
        QStringList hits;                 // 搜索结果行
        QStringList fileOrder;            // 命中的文件（去重、保持顺序）
        QHash<QString, int> fileHits;     // 每个文件命中几处
        int total = 0;                    // 总命中数（不受行数上限限制，用于 count 收尾）

        std::function<bool(const QString &)> walk = [&](const QString &dirPath) -> bool {
            const QFileInfoList infos = QDir(dirPath).entryInfoList(
                QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::DirsFirst | QDir::Name);
            for (const QFileInfo &fi : infos) {
                if (fi.isDir()) {
                    if (!onlyFile.isEmpty()) continue;      // 指定了单个文件，别的子目录不用翻
                    const QString n = fi.fileName();
                    if (n == QLatin1String(".git") || n == QLatin1String("__pycache__")
                        || n == QLatin1String("node_modules") || n == QLatin1String("build"))
                        continue;
                    if (!walk(fi.absoluteFilePath())) return false;
                    continue;
                }
                if (!onlyFile.isEmpty()
                    && fi.canonicalFilePath() != onlyFile) continue;
                if (!extOk(fi)) continue;

                const QString rel = QDir(m_dir).relativeFilePath(fi.absoluteFilePath());

                if (nameMode) {
                    if (!nameRe.match(rel).hasMatch() && !nameRe.match(fi.fileName()).hasMatch())
                        continue;
                    if (!fileHits.contains(rel)) fileOrder << rel;
                    ++fileHits[rel];
                    ++total;
                    if (onlyFiles || countOnly) {
                        if (fileOrder.size() >= kMax) return false;
                    } else {
                        hits << QStringLiteral("%1  (%2 B)").arg(rel).arg(fi.size());
                        if (hits.size() >= kMax) return false;
                    }
                    continue;
                }

                if (fi.size() > 2 * 1024 * 1024) continue;      // 大文件跳过
                QFile f(fi.absoluteFilePath());
                if (!f.open(QIODevice::ReadOnly)) continue;
                const QByteArray bytes = f.readAll();
                f.close();
                if (bytes.contains('\0')) continue;             // 二进制跳过

                const QStringList ls = QString::fromUtf8(bytes).split('\n');
                for (int i = 0; i < ls.size(); ++i) {
                    const QString &ln = ls.at(i);
                    const bool ok = useRegex ? re.match(ln).hasMatch()
                                             : ln.contains(pattern, Qt::CaseInsensitive);
                    if (!ok) continue;
                    ++total;
                    if (!fileHits.contains(rel)) { fileOrder << rel; fileHits[rel] = 0; }
                    ++fileHits[rel];
                    if (!onlyFiles && !countOnly) {
                        hits << QStringLiteral("%1:%2: %3")
                                    .arg(rel).arg(i + 1).arg(ln.trimmed().left(200));
                        // p4 > 0：把上下几行一起带上（缩进保留），定位后可以直接照着改
                        if (ctx > 0) {
                            for (int k = i - ctx; k <= i + ctx; ++k) {
                                if (k == i || k < 0 || k >= ls.size()) continue;
                                hits << QStringLiteral("    %1| %2")
                                            .arg(k + 1).arg(ls.at(k).left(160));
                            }
                        }
                        if (hits.size() >= kMax) return false;
                    }
                }
                if ((onlyFiles || countOnly) && fileOrder.size() >= kMax) return false;
            }
            return true;
        };
        walk(root.absolutePath());

        if (total == 0) {
            result = nameMode ? QStringLiteral("（没有匹配的文件名）") : QStringLiteral("（没搜到）");
        } else if (onlyFiles) {
            QStringList out;
            for (const QString &f : std::as_const(fileOrder))
                out << QStringLiteral("%1  (%2 处)").arg(f).arg(fileHits.value(f));
            result = QStringLiteral("命中 %1 个文件：\n%2").arg(out.size()).arg(out.join('\n'));
        } else if (countOnly) {
            QStringList out;
            for (const QString &f : std::as_const(fileOrder))
                out << QStringLiteral("%1: %2").arg(f).arg(fileHits.value(f));
            result = QStringLiteral("共 %1 处，分布在 %2 个文件：\n%3")
                         .arg(total).arg(out.size()).arg(out.join('\n'));
        } else {
            result = hits.join('\n');
        }

        if ((!onlyFiles && !countOnly && hits.size() >= kMax)
            || ((onlyFiles || countOnly) && fileOrder.size() >= kMax))
            result += QStringLiteral("\n…（只列了前 %1 条，加 p3 扩展名过滤、p2 限定子目录，或换个更具体的关键词）").arg(kMax);
    
    } else if (tool_name == "edit_file") {
        // ---------- 精确改 ----------
        // 默认仍然要求「原文唯一」；p4 可以指定第 N 处或 all，
        // p2 以 re: 开头则按正则替换（p3 里可以用 \1 \2 回引）。
        const QString rel = obj["p1"].toString().trimmed();
        const QString oldSeg = obj["p2"].toString();
        const QString newSeg = obj["p3"].toString();
        const QString which  = obj["p4"].toString().trimmed();
        if (rel.isEmpty())   return "错误：文件路径不能为空 (p1)";
        if (oldSeg.isEmpty()) return "错误：要替换的原文不能为空 (p2)";

        const QString abs = QDir(m_dir).filePath(rel);
        QFileInfo fi(abs);
        if (!fi.exists() || !fi.isFile()) return "错误：文件不存在：" + rel;

        const QString text = readAllTextUtf8(abs);
        const bool useRe = oldSeg.startsWith(QLatin1String("re:"));
        const QString pat = useRe ? oldSeg.mid(3) : oldSeg;
        if (pat.isEmpty()) return "错误：re: 后面要写正则，现在是空的";

        int want = 0;          // 0 = 必须唯一；-1 = 全部；>0 = 第 N 处
        if (which.compare(QLatin1String("all"), Qt::CaseInsensitive) == 0
            || which == QStringLiteral("全部") || which == QStringLiteral("*")) {
            want = -1;
        } else if (!which.isEmpty()) {
            bool ok = false;
            const int w = which.toInt(&ok);
            if (!ok || w < 1) return "错误：p4（第几处）写 1、2… 或 all";
            want = w;
        }

        const auto lineOf = [&text](int pos) { return text.left(pos).count(QLatin1Char('\n')) + 1; };

        int total = 0;
        QStringList atLines;
        if (useRe) {
            QRegularExpression re(pat);
            if (!re.isValid()) return "错误：正则写法不对：" + re.errorString();
            QRegularExpressionMatchIterator it = re.globalMatch(text);
            while (it.hasNext()) {
                const QRegularExpressionMatch m = it.next();
                if (m.capturedLength() <= 0) continue;      // 纯断言不算一处（免得死循环）
                ++total;
                if (atLines.size() < 10) atLines << QString::number(lineOf(m.capturedStart()));
            }
            if (total == 0)
                return QStringLiteral("错误：%1 里没有匹配 /%2/ 的内容（正则区分整行上下文的话先用 grep_files re: 确认）。")
                           .arg(rel, pat);
        } else {
            int pos = text.indexOf(oldSeg);
            while (pos >= 0) {
                ++total;
                if (atLines.size() < 10) atLines << QString::number(lineOf(pos));
                pos = text.indexOf(oldSeg, pos + oldSeg.size());
            }
            if (total == 0) {
                int at = 0;
                // ⚠ 变量名不能叫 near：windef.h 里有 #define near（老式 near/far 指针），
                // `const QString near = ...` 会被替换成 `const QString = ...`（C2513）
                const QString nearSeg = nearestSnippet(text, oldSeg, &at);
                QString msg = QStringLiteral("错误：") + rel
                              + QStringLiteral(" 里找不到这段原文（必须逐字一致：缩进、空行、全角半角都不能差）。");
                if (!nearSeg.isEmpty())
                    msg += QStringLiteral("\n最像的是第 ") + QString::number(at)
                           + QStringLiteral(" 行附近：\n") + nearSeg
                           + QStringLiteral("\n按这里的实际原文再改一次；或者改用 edit_lines 的锚点写法"
                                            "（p2 = \"起始行文字~结束行文字\"），它不看行号。");
                else
                    msg += QStringLiteral("\n整份文件里没有相近的行 —— 先用 grep_files 确认这段代码还在不在、"
                                          "是不是已经被改过或删掉了。");
                return msg;
            }
        }

        if (total > 1 && want == 0)
            return QStringLiteral("错误：这段内容在 %1 里出现了 %2 次（第 %3 行），不确定改哪处。"
                                  "要么把上下文多带几行让原文唯一，要么用 p4=2 指定第几处、p4=all 全改。")
                       .arg(rel).arg(total).arg(atLines.join(QStringLiteral("、")));
        if (want > total)
            return QStringLiteral("错误：只找到 %1 处，你指定的是第 %2 处（%3）。")
                       .arg(total).arg(want).arg(rel);

        QString out = text;
        int hitLine = 0;

        if (useRe) {
            QRegularExpression re(pat);
            out = text;
            if (want == -1) {
                // 全部替换：Qt 的 replace(re, after) 支持 \1 \2 回引
                int n = 0;
                QRegularExpressionMatchIterator it0 = re.globalMatch(out);
                while (it0.hasNext()) { it0.next(); ++n; }
                out.replace(re, newSeg);
                hitLine = atLines.isEmpty() ? 0 : atLines.first().toInt();
                result = QStringLiteral("已按正则 /") + pat + QStringLiteral("/ 替换 ") + QString::number(n)
                       + QStringLiteral(" 处（") + rel + QStringLiteral("）");
            } else {
                const int target = (want == 0) ? 1 : want;
                int n = 0, s = -1, len = 0;
                QRegularExpressionMatchIterator it = re.globalMatch(text);
                while (it.hasNext()) {
                    const QRegularExpressionMatch m = it.next();
                    if (m.capturedLength() <= 0) continue;
                    if (++n == target) { s = m.capturedStart(); len = m.capturedLength(); break; }
                }
                if (s < 0) return QStringLiteral("错误：没找到第 %1 处匹配（%2）").arg(target).arg(rel);
                QString seg = text.mid(s, len);
                seg.replace(re, newSeg);
                out = text.left(s) + seg + text.mid(s + len);
                hitLine = lineOf(s);
                result = QStringLiteral("已按正则 /") + pat + QStringLiteral("/ 替换第 ") + QString::number(target)
                       + QStringLiteral(" 处（") + rel + QStringLiteral(" 第 ") + QString::number(hitLine)
                       + QStringLiteral(" 行）");
            }
        } else {
            int pos = text.indexOf(oldSeg);
            if (want == -1) {
                out = text;
                out.replace(oldSeg, newSeg);
                hitLine = lineOf(pos);
                // ⚠ 别用 arg() 拼原文片段：片段里可能有 %1/%2 这种字样，后面的 .arg 会二次替换
                result = QStringLiteral("已把「") + oldSeg.left(30) + QStringLiteral("」在 ") + rel
                       + QStringLiteral(" 里全部替换（") + QString::number(total) + QStringLiteral(" 处）");
            } else {
                const int target = (want == 0) ? 1 : want;
                int n = 1;
                while (n < target && pos >= 0) { pos = text.indexOf(oldSeg, pos + oldSeg.size()); ++n; }
                if (pos < 0) return QStringLiteral("错误：没找到第 %1 处（%2）").arg(target).arg(rel);
                out = text;
                out.replace(pos, oldSeg.size(), newSeg);
                hitLine = lineOf(pos);
                result = QStringLiteral("已修改 %1（第 %2 行%3）")
                             .arg(rel).arg(hitLine)
                             .arg(target > 1 ? QStringLiteral("，第 %1 处").arg(target) : QString());
            }
        }

        buildLineDiff(text, out, &m_diffHtml, &m_diffStat);
        result += changeBrief(m_diffStat, text, out);

        QString werr;
        qint64 wroteN = 0;
        if (!writeTextFileChecked(abs, out, false, &werr, &wroteN))
            return QStringLiteral("错误：%1 没写成功（落盘 %2 字节，系统错误：%3）。"
                                  "若错误里带了 .qctmp 路径，说明内容已暂存没丢（把它改回原名即可）；"
                                  "否则原文件未被改动，可直接重试。")
                       .arg(rel).arg(wroteN).arg(werr);
        Q_UNUSED(hitLine);

    } else if (tool_name == "edit_lines") {        // ---------- 按行号 / 锚点改：p2 = "12"、"12-20" 或 "def a~def b" ----------
        const QString rel     = obj["p1"].toString().trimmed();
        const QString range   = obj["p2"].toString().trimmed();
        const QString newSeg  = obj["p3"].toString();
        const QString expect  = obj["p4"].toString();
        if (rel.isEmpty())   return "错误：文件路径不能为空 (p1)";
        if (range.isEmpty()) return "错误：要改哪几行不能为空 (p2)，写 12、12-20，或锚点 \"def a~def b\"";

        const QString abs = QDir(m_dir).filePath(rel);
        QFileInfo fi(abs);
        if (!fi.exists() || !fi.isFile()) return "错误：文件不存在：" + rel;

        // ⚠ 顺序很重要：以前先解析行号、后拆行 —— 现在锚点要靠内容找行，必须先有 lines。
        const QString src = readAllTextUtf8(abs);
        const bool crlf = src.contains(QLatin1String("\r\n"));
        QString work = src;
        if (crlf) work.replace(QLatin1String("\r\n"), QLatin1String("\n"));

        QStringList lines = work.split(QLatin1Char('\n'));
        int last = lines.size();
        if (last > 0 && lines.last().isEmpty()) --last;    // 末尾换行不算一行

        int a = 0, b = 0;
        if (range.contains(QLatin1Char('~'))) {
            // ── 锚点模式：p2 = "起始行文字~结束行文字"（按内容找，完全不吃行号）──
            // 结束锚点那行**保留**，改到它前一行；左半为空 = 改到文件尾。
            const int t = range.indexOf(QLatin1Char('~'));
            const QString s1 = range.left(t).trimmed();
            const QString s2 = range.mid(t + 1).trimmed();
            if (s1.isEmpty())
                return QStringLiteral("错误：锚点写法是「起始行文字~结束行文字」，左半边不能空");
            auto findFrom = [&lines, last](const QString &needle, int fromLine) {
                for (int i = fromLine; i <= last; ++i)
                    if (lines.at(i - 1).contains(needle)) return i;
                return 0;
            };
            a = findFrom(s1, 1);
            if (a == 0)
                return QStringLiteral("错误：找不到锚点「") + s1
                       + QStringLiteral("」所在的行（") + rel + QStringLiteral(" 一共 ")
                       + QString::number(last)
                       + QStringLiteral(" 行）。先用 grep_files 或 read_file 确认它到底长什么样。");
            if (s2.isEmpty()) {
                b = last;
            } else {
                const int e = findFrom(s2, a + 1);
                if (e == 0)
                    return QStringLiteral("错误：从第 ") + QString::number(a)
                           + QStringLiteral(" 行往后找不到结束锚点「") + s2
                           + QStringLiteral("」。给个更靠后的锚点，或者改用行号。");
                b = e - 1;
                while (b > a && lines.at(b - 1).trimmed().isEmpty()) --b;   // 尾部空行别一起吞掉
            }
        } else {
            const int dash = range.indexOf(QLatin1Char('-'));
            bool ok1 = false;
            if (dash < 0) {
                a = range.toInt(&ok1);
                b = a;
                if (!ok1 || a < 1)
                    return QStringLiteral("错误：行号写法不对：") + range
                           + QStringLiteral("。用 12、12-20，或锚点 \"def a~def b\"");
            } else {
                bool ok2 = false;
                a = range.left(dash).trimmed().toInt(&ok1);
                b = range.mid(dash + 1).trimmed().toInt(&ok2);
                if (!ok1 || !ok2 || a < 1 || b < 1)
                    return QStringLiteral("错误：行号写法不对：") + range
                           + QStringLiteral("。用 12、12-20，或锚点 \"def a~def b\"");
                if (b < a) { const int t = a; a = b; b = t; }
            }
            if (b > last) b = last;
            if (a > last)
                return QStringLiteral("错误：起始行 %1 超出范围，%2 一共 %3 行。先 read_file 看清行号再改。")
                           .arg(a).arg(rel).arg(last);
        }

        // ── ① 内容校验（p4）：先核对第 a-b 行确实是你以为的那几行 ──
        // 不做这步就是这次事故的样子：行号偏了照样照改，一错再错，最后结构被切碎。
        if (!expect.trimmed().isEmpty()) {
            QStringList ex = expect.split(QLatin1Char('\n'));
            while (!ex.isEmpty() && ex.last().trimmed().isEmpty()) ex.removeLast();
            while (!ex.isEmpty() && ex.first().trimmed().isEmpty()) ex.removeFirst();
            const int n = b - a + 1;
            QString why;
            if (ex.size() != n) {
                why = QStringLiteral("你给了 ") + QString::number(ex.size())
                      + QStringLiteral(" 行 expect，但第 ") + QString::number(a) + QStringLiteral("-")
                      + QString::number(b) + QStringLiteral(" 行是 ") + QString::number(n)
                      + QStringLiteral(" 行");
            } else {
                for (int i = 0; i < n; ++i) {
                    if (lines.at(a - 1 + i).trimmed() == ex.at(i).trimmed()) continue;
                    why = QStringLiteral("第 ") + QString::number(a + i)
                          + QStringLiteral(" 行应该是「") + ex.at(i).trimmed().left(80)
                          + QStringLiteral("」，实际是「") + lines.at(a - 1 + i).trimmed().left(80)
                          + QStringLiteral("」");
                    break;
                }
            }
            if (!why.isEmpty())
                return QStringLiteral("错误：一个字节都没改。p4 校验没过 —— ") + why
                       + QStringLiteral("\n文件已经不是你读它时的样子了（行号变了）。第 ")
                       + QString::number(qMax(1, a - 2)) + QStringLiteral("-")
                       + QString::number(qMin(last, b + 2)) + QStringLiteral(" 行现在是：\n")
                       + aroundLines(lines, a, 3)
                       + QStringLiteral("\n重新 read_file 看这段再改；或者把 p2 写成锚点")
                       + QStringLiteral("（例：\"def cat_panel~def item_panel\"），锚点不看行号。");
        }

        QStringList ins;
        if (!newSeg.isEmpty()) {
            ins = newSeg.split(QLatin1Char('\n'));
            if (ins.size() > 1 && ins.last().isEmpty()) ins.removeLast();   // 结尾多给的换行
        }

        QStringList outLines;
        outLines.append(lines.mid(0, a - 1));   // 第 1 行 ~ 第 a-1 行
        outLines.append(ins);                   // 新内容
        outLines.append(lines.mid(b));           // 第 b 行之后
        QString out = outLines.join(QLatin1Char('\n'));
        if (crlf) out.replace(QLatin1String("\n"), QLatin1String("\r\n"));

        buildLineDiff(src, out, &m_diffHtml, &m_diffStat);

        QString werr;
        qint64 wroteN = 0;
        if (!writeTextFileChecked(abs, out, false, &werr, &wroteN))
            return QStringLiteral("错误：%1 没写成功（落盘 %2 字节，系统错误：%3）。"
                                  "若错误里带了 .qctmp 路径，说明内容已暂存没丢（把它改回原名即可）；"
                                  "否则原文件未被改动，可直接重试。")
                       .arg(rel).arg(wroteN).arg(werr);

        result = QStringLiteral("改好了：%1 第 %2%3 行 → 换成 %4 行新内容")
                     .arg(rel)
                     .arg(a)
                     .arg(b != a ? QStringLiteral("-%1").arg(b) : QString())
                     .arg(ins.size());
        if (range.contains(QLatin1Char('~')))
            result += QStringLiteral("（锚点定位，实际落在第 %1-%2 行）").arg(a).arg(b);
        // ── ② 改完把 diff 和结构变化直接回给模型：+18 −15 一眼看见，少了个函数当场知道 ──
        result += changeBrief(m_diffStat, src, out);

    } else if (tool_name == "w_file") {
        // ---------- 写文件 ----------
        QString fileName = obj["p1"].toString().trimmed();
        QString content  = obj["p2"].toString();

        // 模型偶尔把两个参数传反（p1 塞整段代码、p2 塞文件名）：不拦的话会把代码当路径，
        // 或者拿文件名覆盖掉真文件。路径里不可能有换行，反过来内容一般是文件名的形态就交换。
        auto looksLikePath = [](const QString &s) {
            if (s.isEmpty() || s.contains(QLatin1Char('\n')) || s.size() > 200) return false;
            static const QStringList exts = { QStringLiteral(".py"), QStringLiteral(".json"),
                                              QStringLiteral(".txt"), QStringLiteral(".md"),
                                              QStringLiteral(".js"), QStringLiteral(".html"),
                                              QStringLiteral(".css"), QStringLiteral(".yml"),
                                              QStringLiteral(".ini"), QStringLiteral(".csv") };
            for (const QString &e : exts)
                if (s.endsWith(e, Qt::CaseInsensitive)) return true;
            return false;
        };
        bool swapped = false;
        const bool p1Nl = fileName.contains(QLatin1Char('\n'));
        const bool p2Nl = content.contains(QLatin1Char('\n'));
        if ((p1Nl && !p2Nl) || (!p1Nl && !p2Nl && !looksLikePath(fileName) && looksLikePath(content))) {
            const QString t = fileName; fileName = content; content = t;
            swapped = true;
        }

        if (fileName.isEmpty()) return "错误：写文件必须提供文件路径 (p1)";

        QString fullPath = QDir(m_dir).filePath(fileName);

        // 空内容 + 原文件非空 = 极可能是参数传丢/传错。真清空请先 delete_file。
        if (content.isEmpty()) {
            const QFileInfo ef(fullPath);
            if (ef.exists() && ef.size() > 0)
                return QStringLiteral("错误：p2（文件内容）是空的，但 %1 已有 %2 字节。"
                                      "要清空请先 delete_file 再写；只改几行用 edit_lines —— "
                                      "这样直接写会把原内容抹掉，多半是参数传错了。")
                           .arg(fileName).arg(ef.size());
        }

        // 【新增】确保目标文件的父目录存在
        QDir parentDir = QFileInfo(fullPath).dir();
        if (!parentDir.exists()) {
            if (!parentDir.mkpath(".")) {
                return "错误：无法创建目录 " + parentDir.path();
            }
        }

        // 写之前先留一份原文，落盘后算行级 diff（哪几行新增、哪几行删掉）
        QString oldText;
        {
            QFile of(fullPath);
            if (of.open(QIODevice::ReadOnly | QIODevice::Text)) {
                QTextStream in(&of);
#if QT_VERSION >= QT_VERSION_CHECK(6,0,0)
                in.setEncoding(QStringConverter::Utf8);
#else
                in.setCodec("UTF-8");
#endif
                oldText = in.readAll();
                of.close();
            }
        }
        buildLineDiff(oldText, content, &m_diffHtml, &m_diffStat);

        QString werr;
        qint64 wroteN = 0;
        if (!writeTextFileChecked(fullPath, content, false, &werr, &wroteN))
            return QStringLiteral("错误：写入 %1 失败（内容 %2 字符，实际落盘 %3 字节，系统错误：%4）。"
                                  "若错误里带了 .qctmp 路径，说明内容已暂存没丢（把它改回原名即可）；"
                                  "否则原文件未被改动，可直接重试。")
                       .arg(fileName).arg(content.size()).arg(wroteN).arg(werr);
        result = QStringLiteral("写入成功，已保存至文件：%1（%2 字节）").arg(fileName).arg(wroteN);
        // 整体重写最怕「结构被切碎」：把行级 diff 和 def/class 增减一起回给模型
        result += changeBrief(m_diffStat, oldText, content);
        if (swapped)
            result.prepend(QStringLiteral("（检测到 p1/p2 传反了，已自动换回来）"));

    } else if (tool_name == "read_file") {
        // ---------- 读文件 ----------
        // 默认按文本：p2 起始行（1 起） p3 行数（默认 400，最多 2000）
        // p4 = hex / base64：按字节读，p2 起始字节（默认 0） p3 字节数（默认 256，最多 4096）
        //   看文件头、核对魔数、判断二进制格式都走这条路（2026-12-14 加）
        const QString fileName = obj["p1"].toString().trimmed();
        if (fileName.isEmpty()) return "错误：读文件必须提供文件路径 (p1)";

        // p1 允许 `..` / `~` / 绝对路径（读系统 DLL、Qt 头、别的目录都行）
        const QString fullPath = resolveToolPath(m_dir, fileName);
        QFileInfo fi(fullPath);
        if (!fi.exists() || !fi.isFile())
            return "错误：文件不存在：" + fullPath;

        const QString fmt = obj["p4"].toString().trimmed().toLower();
        bool asHex = fmt.contains(QLatin1String("hex"));
        const bool asB64 = !asHex && (fmt.contains(QLatin1String("base64"))
                                      || fmt.contains(QLatin1String("b64")));
        // 给了别的值（binary / bin / raw …）就当 hex：反正目的都是看字节
        if (!fmt.isEmpty() && !asHex && !asB64
            && !fmt.contains(QLatin1String("text")) && !fmt.contains(QLatin1String("utf"))
            && !fmt.contains(QLatin1String("plain")))
            asHex = true;

        if (asHex || asB64) {
            const qint64 total = fi.size();
            qint64 off = qint64(argInt(obj, QStringLiteral("p2"), 0));
            if (off < 0) off = 0;
            int nbytes = argInt(obj, QStringLiteral("p3"), 0);
            if (nbytes <= 0) nbytes = 256;
            nbytes = qBound(1, nbytes, 4096);

            if (off >= total)
                return QStringLiteral("错误：起始字节 ") + QString::number(off)
                     + QStringLiteral(" 超过文件大小（") + QString::number(total) + QStringLiteral(" 字节）。");

            QFile f(fullPath);
            if (!f.open(QIODevice::ReadOnly))
                return QStringLiteral("错误：打不开文件：") + f.errorString();
            const QByteArray head = f.read(512);        // 头部整段：识别格式用
            if (!f.seek(off)) {
                f.close();
                return QStringLiteral("错误：定位到字节 ") + QString::number(off) + QStringLiteral(" 失败。");
            }
            const QByteArray buf = f.read(nbytes);
            f.close();
            if (buf.isEmpty()) return QStringLiteral("错误：偏移处没读到内容。");

            QString result = QStringLiteral("文件：") + fileName
                           + QStringLiteral("（共 ") + QString::number(total) + QStringLiteral(" 字节）\n")
                           + QStringLiteral("头部识别：") + sniffHeadFormat(head) + QLatin1Char('\n')
                           + (asHex ? QStringLiteral("hex") : QStringLiteral("base64"))
                           + QStringLiteral(" 视图：偏移 ") + QString::number(off)
                           + QStringLiteral("，共 ") + QString::number(buf.size()) + QStringLiteral(" 字节\n\n");
            if (asHex) {
                result += hexDumpBytes(buf, off);
            } else {
                QString s = QString::fromLatin1(buf.toBase64());
                for (int i = 76; i < s.size(); i += 77) s.insert(i, QLatin1Char('\n'));
                result += s + QLatin1Char('\n');
            }
            if (off + buf.size() < total)
                result += QStringLiteral("\n…（还有 ") + QString::number(total - off - buf.size())
                        + QStringLiteral(" 字节没读；接着看用 p2=起始字节 p3=字节数）");
            return result;
        }

        if (fi.size() > 4 * 1024 * 1024)
            return QStringLiteral("错误：文件太大（%1 MB），别整份读，用 grep_files 定位后再按行读。")
                       .arg(fi.size() / 1024.0 / 1024.0, 0, 'f', 1);

        QString all = readAllTextUtf8(fullPath);
        all.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        const QStringList lines = all.split(QLatin1Char('\n'));
        const int total = lines.size();

        int start = argInt(obj, QStringLiteral("p2"), 0);
        if (start < 1) start = 1;
        int count = argInt(obj, QStringLiteral("p3"), 0);
        if (count <= 0) count = 400;
        if (count > 2000) count = 2000;

        if (start > total)
            return QStringLiteral("错误：起始行 %1 超过文件总行数 %2。").arg(start).arg(total);

        const int end = qMin(total, start + count - 1);
        QStringList seg = lines.mid(start - 1, end - start + 1);
        // 单行也可能极长（压缩过的 js、一整行 base64）：逐行截断，
        // 否则一行就能把几 MB 塞进上下文
        for (QString &ln : seg) {
            const int n = ln.size();
            if (n > 2000)
                ln = ln.left(2000) + QStringLiteral("  …（本行共 %1 字符，已截断）").arg(n);
        }
        result = seg.join(QLatin1Char('\n'));

        if (start > 1 || end < total) {
            result += QStringLiteral("\n\n…（全文共 %1 行，这里只给了第 %2-%3 行；"
                                     "用 p2=起始行 p3=行数 看其它部分）")
                          .arg(total).arg(start).arg(end);
        }
        // 二进制文件按文本读会失真（NUL 被吞、非法 UTF-8 变问号）→ 提醒一句，
        // 别让模型拿这堆乱码去判断「这文件是什么格式」
        if (all.contains(QChar(0)) || all.contains(QChar(0xFFFD))) {
            result.prepend(QStringLiteral("⚠ 这个文件含二进制内容（NUL 或非法 UTF-8），"
                                          "按文本读到的是失真结果；要看真实字节/文件头请用 p4=hex\n\n"));
        }

    } else if (tool_name == "exec_cmd") {
        QString cmd = obj["p1"].toString();
        if (cmd.isEmpty()) {
            return "错误：执行命令不能为空 (p1)";
        }
        // p2 = 超时秒数（可空）。装依赖、跑构建这类别用 30 秒糊弄，默认给 60，最多 600。
        int timeoutSec = argInt(obj, QStringLiteral("p2"), 60);
        if (timeoutSec <= 0) timeoutSec = 60;
        timeoutSec = qBound(5, timeoutSec, 600);

        if (!confirmCommandExecution(model,cmd, this)) {
            return "管理员阻止了本次cmd的执行 可能误点 或者代码可能危害系统";
        }

        QProcess process;
        process.setWorkingDirectory(m_dir);
        process.setProcessChannelMode(QProcess::SeparateChannels);

#if defined(Q_OS_WIN)
        process.start(QStringLiteral("cmd.exe"), QStringList() << QStringLiteral("/c") << cmd);
#else
        process.start(QStringLiteral("/bin/sh"), QStringList() << QStringLiteral("-c") << cmd);
#endif

        // ⚠ 这个工具跑在 AI 的后台线程（m_execThread），**不是** GUI 线程。
        //   而 QCoreApplication::processEvents() 在非 GUI 线程是空操作（该线程没有 eventDispatcher），
        //   所以以前那套「转事件循环轮询」在这儿等于干等：命令明明在跑、输出也没人读，
        //   一路等到 30 秒超时才回来 —— 对话看起来就是卡死/无响应。
        //   正确姿势只有两条：
        //     ① 只用 QProcess 自带的阻塞 API（内部 WaitForSingleObject，不需要事件循环）；
        //     ② **边跑边读**管道 —— 只在结束时 readAll，输出一超过管道缓冲，子进程自己就堵死了。
        if (!process.waitForStarted(5000)) {
            const QString e = process.errorString();
            process.kill();
            return QStringLiteral("错误：命令启动失败：") + e;
        }

        QByteArray outKeep, errKeep;
        qint64 outDrop = 0, errDrop = 0;
        const int keepMax = 200 * 1024;      // 塞回上下文的输出上限，超出只留开头（后面继续读，只是丢掉）

        auto drain = [&]() {
            const QByteArray o = process.readAllStandardOutput();
            const QByteArray e = process.readAllStandardError();
            if (!o.isEmpty()) {
                const int room = keepMax - outKeep.size();
                if (room > 0) outKeep += o.left(room);
                if (o.size() > qMax(0, room)) outDrop += o.size() - qMax(0, room);
            }
            if (!e.isEmpty()) {
                const int room = keepMax - errKeep.size();
                if (room > 0) errKeep += e.left(room);
                if (e.size() > qMax(0, room)) errDrop += e.size() - qMax(0, room);
            }
        };

        bool timedOut = false;
        QElapsedTimer t0;
        t0.start();
        for (;;) {
            if (qxzd) {                                   // 用户点了「中断」
                process.kill();
                process.waitForFinished(2000);
                drain();
                return "错误：用户中断了命令执行。";
            }
            // 每 100ms 醒一次：把输出读走（防管道写满堵死子进程），也顺手看中断/超时
            process.waitForReadyRead(100);
            drain();
            if (process.state() == QProcess::NotRunning) break;
            if (t0.elapsed() > qint64(timeoutSec) * 1000) { timedOut = true; break; }
        }

        if (timedOut) {
            process.kill();
            process.waitForFinished(2000);
            drain();
        } else {
            process.waitForFinished(2000);   // 收尾：把管道里剩下的读完
            drain();
        }

        // 组装返回结果
        QString result = timedOut
                             ? QStringLiteral("命令执行超时（%1 秒），已强制终止。\n").arg(timeoutSec)
                             : QStringLiteral("命令执行完毕。\n");
        if (!outKeep.isEmpty()) {
            // fromLocal8Bit：Windows 下 cmd 输出是本地代码页（GBK），直接 UTF-8 解会乱码
            result += "【标准输出】\n" + QString::fromLocal8Bit(outKeep) + "\n";
        }
        if (!errKeep.isEmpty()) {
            result += "【标准错误】\n" + QString::fromLocal8Bit(errKeep) + "\n";
        }
        if (outKeep.isEmpty() && errKeep.isEmpty()) {
            result += "无输出内容。";
        }
        if (outDrop + errDrop > 0) {
            result += QStringLiteral("\n…（输出过长，已丢弃 %1 字节；要全量就重定向到文件再 read_file）")
                          .arg(outDrop + errDrop);
        }
        return result;
    }else if(tool_name == "byss")
    {
        int y = argInt(obj, QStringLiteral("p2"), 1);
        if(y<=0) y=1;
        QString werr;
        result = bingSearchText(obj["p1"].toString(), y, werr);
        if (result.isEmpty()) result = "错误：" + werr;
    }else if(tool_name == "llwye")
    {
        const QString url = obj["p1"].toString();
        const QString prompt = obj["p2"].toString().trimmed();
        int maxChars = argInt(obj, QStringLiteral("p3"), 60000);
        if (maxChars <= 0) maxChars = 60000;
        maxChars = qBound(200, maxChars, 120000);
        const QString mode = obj["p4"].toVariant().toString().trimmed();
        const int offset = argInt(obj, QStringLiteral("p5"), 0);
        result = runLlwyeTool(url, prompt, maxChars, mode, offset, model);
    }
    else if (tool_name == "delete_file") {
        QString filePath = obj["p1"].toString();
        if (filePath.isEmpty()) {
            return "错误：文件路径不能为空 (p1)";
        }

        // 基于 m_dir 转为绝对路径（若已是绝对路径则保持不变）
        QString absPath = QDir(m_dir).absoluteFilePath(filePath);
        QFileInfo info(absPath);
        if (!info.exists()) {
            return "错误：文件不存在：" + absPath;
        }
        if (!info.isFile()) {
            return "错误：路径指向的不是一个文件：" + absPath;
        }

        QFile file(absPath);
        // 删之前先读一遍：标签上就能看到「删掉了哪些行」
        buildLineDiff(readAllTextUtf8(absPath), QString(), &m_diffHtml, &m_diffStat);
        if (!file.remove()) {
            return "错误：删除文件失败：" + file.errorString();
        }
        return "文件删除成功：" + filePath;
    }
    else if (tool_name == "append_file") {
        QString filePath = obj["p1"].toString();
        QString content = obj["p2"].toString();   // 内容从 p2 获取
        if (filePath.isEmpty()) {
            return "错误：文件路径不能为空 (p1)";
        }

        // 基于 m_dir 转为绝对路径
        QString absPath = QDir(m_dir).absoluteFilePath(filePath);
        // 追加的几行记成「新增行」（读一次，别读两遍）
        const QString before = readAllTextUtf8(absPath);
        buildLineDiff(before, before + content, &m_diffHtml, &m_diffStat);

        QString werr;
        qint64 wroteN = 0;
        if (!writeTextFileChecked(absPath, content, true, &werr, &wroteN))
            return QStringLiteral("错误：追加到 %1 失败（本次 %2 字节，系统错误：%3）。")
                       .arg(filePath).arg(wroteN).arg(werr);

        return QStringLiteral("内容追加成功：%1（+%2 字节）").arg(absPath).arg(wroteN)
               + changeBrief(m_diffStat, before, before + content);
    }
    else if(tool_name == "LoadPlugin"){
        // 载入/重载完直接回一份「自检报告」：以前 fun 写错函数名、正则写错、定时任务没登记，
        // 框架只 qWarning 一句就过去了，AI 完全不知道 —— 只能靠猜「为什么这条指令不理人」。
        auto buildReport = [&](int idx, const QString &head) -> QString {
            if (idx < 0 || idx >= m_pluginList.size()) return head;
            const PluginInfo &p = m_pluginList[idx];

            QStringList out;
            out << QStringLiteral("%1：%2%3").arg(head, p.name,
                                                  p.version.isEmpty()
                                                      ? QString()
                                                      : QStringLiteral("（v%1）").arg(p.version));

            const QStringList rules = pluginRuleLines(p);
            if (rules.isEmpty())
                out << QStringLiteral("指令：0 条 —— 插件没注册任何规则（只写了 on_message 老式入口？）");
            else
                out << QStringLiteral("指令 %1 条：\n%2").arg(rules.size()).arg(rules.join(QLatin1Char('\n')));

            if (!p.loadNotes.isEmpty())
                out << QStringLiteral("⚠ 载入时跳过了 %1 处（以前是静默忽略的，多半就是你要找的 bug）：\n  %2")
                           .arg(p.loadNotes.size()).arg(p.loadNotes.join(QStringLiteral("\n  ")));

            QStringList tasks;
            if (schedule) {
                // owner = 插件注册定时任务时打的标记，现在是**插件名**（uuid 每次加载都变，不能当归属）
                const QString ownerTag = p.name.isEmpty() ? p.uuid : p.name;
                for (auto it = schedule->tasksMap.cbegin(); it != schedule->tasksMap.cend(); ++it) {
                    for (const ScheduleTask &t : it.value()) {
                        const bool mine = (!ownerTag.isEmpty() && (t.owner == ownerTag || t.owner == p.uuid))
                                          || (!p.name.isEmpty()
                                               && (t.replyContent.contains(p.name) || t.remark.contains(p.name)))
                                          || (!p.uuid.isEmpty() && t.replyContent.contains(p.uuid));
                        if (!mine) continue;
                        tasks << QStringLiteral("  ·「%1」appid=%2")
                                     .arg(t.remark.isEmpty() ? QStringLiteral("(无备注)") : t.remark)
                                     .arg(it.key());
                    }
                }
            }
            out << (tasks.isEmpty()
                        ? QStringLiteral("定时任务：0 条（既没有 owner 标记，代码/备注里也没有本插件名 —— "
                                         "可能注册了但认领不到；重载一次让 on_enable 重新 add_timer 即可）")
                        : QStringLiteral("定时任务 %1 条：\n%2").arg(tasks.size()).arg(tasks.join(QLatin1Char('\n'))));

            bool hasUnload = false;
            if (p.type == 0) {
                py::gil_scoped_acquire gil;
                try { hasUnload = p.python.onUnload ? true : false; }
                catch (const std::exception &) { PyErr_Clear(); }
            }
            if (!tasks.isEmpty() && p.type == 0 && !hasUnload)
                out << QStringLiteral("⚠ 这个插件没写 on_unload：重载/卸载时框架会顺手清掉上面这些任务"
                                      "（按 owner=插件名 匹配，在 uninstall 阶段做）；"
                                      "但加 owner 标记之前登记的老任务清不到，那部分会变成孤儿继续跑 —— "
                                      "热重载感觉「越测越乱」多半是它");
            return out.join(QStringLiteral("\n\n"));
        };

        QString path = subTextReplace(m_dir, QCoreApplication::applicationDirPath()+"/","");
        int index = pluginPage->findPluginIndex(path);

        // p1 = 要重载哪个插件（可空 = 当前工作台打开的插件）。
        // 按 插件名 / id / 目录名 找（精确优先，其次忽略大小写包含），找不到再试路径 / uuid / 插件目录。
        const QString targetName = obj["p1"].toString().trimmed();
        if (!targetName.isEmpty()) {
            int exact = -1, fuzzy = -1;
            const QString want = targetName.toLower();
            for (int i = 0; i < m_pluginList.size(); ++i) {
                const PluginInfo &p = m_pluginList[i];
                const QStringList names{p.name, p.id, QFileInfo(p.path).fileName()};
                for (const QString &nm : names) {
                    if (nm.isEmpty()) continue;
                    if (nm.compare(want, Qt::CaseInsensitive) == 0) { exact = i; break; }
                    if (fuzzy < 0 && nm.toLower().contains(want)) fuzzy = i;
                }
                if (exact >= 0) break;
            }
            index = exact >= 0 ? exact : fuzzy;
            if (index < 0) {
                const QString normPath = subTextReplace(
                    QDir(m_dir).absoluteFilePath(targetName), QCoreApplication::applicationDirPath()+"/","");
                index = pluginPage->findPluginIndex(targetName);
                if (index < 0) index = pluginPage->findPluginIndex(normPath);
                if (index < 0) {
                    // 还没载入过的插件目录：换 path 走下面的 LoadPlugin(path...) 新载入
                    const QString absDir = QDir::isAbsolutePath(targetName)
                                               ? targetName
                                               : QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(targetName);
                    if (QDir(absDir).exists()) {
                        path = subTextReplace(QDir::cleanPath(absDir), QCoreApplication::applicationDirPath()+"/","");
                    } else {
                        QStringList names;
                        for (const PluginInfo &p : std::as_const(m_pluginList))
                            if (!p.name.isEmpty()) names << p.name;
                        return QStringLiteral("找不到插件「%1」（p1 填插件列表里的名字/关键字/目录）。已载入的插件：%2")
                                   .arg(targetName, names.mid(0, 40).join(QStringLiteral("、")));
                    }
                }
            }
        }
        if(index!=-1)
        {
            AppendEventLog("[重载插件]"+m_pluginList[index].name);
            const bool wasEnabled = m_pluginList[index].enabled;
            if (wasEnabled) pluginPage->disable_Plugin(m_pluginList[index]);//调禁用

            pluginPage->uninstall_Plugin(m_pluginList[index]);//里面会重置enabled 变量
            // AI 调 LoadPlugin 就是来测这个插件的：一律置 true。
            // （以前沿用订阅里的 enabled，可能本来就是 false，于是「载入成功」却 testplugin 说「已停用」，
            //   得让用户去手改 config.json —— 2026-12-10 实测踩到）
            m_pluginList[index].enabled = true;

            QString err;
            py::gil_scoped_acquire gil;
            if (m_pluginList[index].type==0)
            {
                err = pluginPage->LoadPlugin_py(m_pluginList[index]);
            }
            if(err.isEmpty())
            {
                QMetaObject::invokeMethod(qApp, [=]() {
                    pluginPage->updatePluginItemInUI(index);
                }, Qt::QueuedConnection);
                pluginPage->Enabled_Plugin(m_pluginList[index]);   // 调 on_enable（内含 owner 标记）
                pluginPage->savePlugins();                          // enabled=true 落到 config.json
                return buildReport(index, wasEnabled
                                              ? QStringLiteral("重载成功")
                                              : QStringLiteral("重载成功（原来停用，已自动 enabled=true 并写进 config.json）"));
            }
            err ="[重载插件]"+m_pluginList[index].name+" 失败 错误信息:"+err+"\n注意 热重载有很多问题 你可能需要让用户重启 才能让代码完整";
            AppendEventLog(err);
            QMetaObject::invokeMethod(qApp, [=]() {
                pluginPage->removePlugin(index);
            }, Qt::QueuedConnection);

            return err;
        }
        QList<int> arr;
        QString err =pluginPage->LoadPlugin(path,0,false,arr);

        if(err.isEmpty()){
            index = pluginPage->findPluginIndex(path);
            if(index!=-1){
                m_pluginList[index].enabled = true;                // 同上：AI 载入就是为了测
                pluginPage->Enabled_Plugin(m_pluginList[index]);   // 调 on_enable（内含 owner 标记）
            }
            pluginPage->savePlugins();
            return buildReport(index, QStringLiteral("载入成功（已自动 enabled=true 并写进 config.json）"));
        }
        return err;
    }
    else if(tool_name == "uninstall_Plugin"){
        QString path = subTextReplace(m_dir, QCoreApplication::applicationDirPath()+"/","");
        int index = pluginPage->findPluginIndex(path);

        // p1 = 要卸载哪个插件（可空 = 当前工作台打开的插件）。
        // 按 插件名 / id / 目录名 找（精确优先，其次忽略大小写包含），找不到再试路径 / uuid。
        const QString targetName = obj["p1"].toString().trimmed();
        if (!targetName.isEmpty()) {
            int exact = -1, fuzzy = -1;
            const QString want = targetName.toLower();
            for (int i = 0; i < m_pluginList.size(); ++i) {
                const PluginInfo &p = m_pluginList[i];
                const QStringList names{p.name, p.id, QFileInfo(p.path).fileName()};
                for (const QString &nm : names) {
                    if (nm.isEmpty()) continue;
                    if (nm.compare(want, Qt::CaseInsensitive) == 0) { exact = i; break; }
                    if (fuzzy < 0 && nm.toLower().contains(want)) fuzzy = i;
                }
                if (exact >= 0) break;
            }
            index = exact >= 0 ? exact : fuzzy;
            if (index < 0) {
                const QString normPath = subTextReplace(
                    QDir(m_dir).absoluteFilePath(targetName), QCoreApplication::applicationDirPath()+"/","");
                index = pluginPage->findPluginIndex(targetName);
                if (index < 0) index = pluginPage->findPluginIndex(normPath);
            }
            if (index < 0) {
                QStringList names;
                for (const PluginInfo &p : std::as_const(m_pluginList))
                    if (!p.name.isEmpty()) names << p.name;
                return QStringLiteral("找不到插件「%1」（p1 填插件列表里的名字/关键字）。已载入的插件：%2")
                           .arg(targetName, names.mid(0, 40).join(QStringLiteral("、")));
            }
        }
        if(index!=-1)
        {
            const QString uname = m_pluginList[index].name;
            QMetaObject::invokeMethod(qApp, [=]() {
                pluginPage->uninstall_Plugin2(index);
                pluginPage->savePlugins();
            }, Qt::QueuedConnection);

            return QStringLiteral("卸载成功（%1） 注意 热重载有很多问题 你可能需要让用户重启 才能让代码完整").arg(uname);
        }

        return targetName.isEmpty()
                   ? QStringLiteral("当前插件未载入 不能卸载")
                   : QStringLiteral("当前插件未载入 不能卸载（p1 填插件列表里的名字/关键字）");
    }
    else if(tool_name == "testplugin"){
        QString path = subTextReplace(m_dir, QCoreApplication::applicationDirPath()+"/","");
        int index = pluginPage->findPluginIndex(path);

        // p7 = 要测哪个插件（可空 = 当前插件）。以前只能测当前插件，
        // AI 想验别的插件（比如「点歌」）一调就撞「当前插件未载入」——
        // 想测别的插件，在插件列表里按 名字 / id / 目录名 找（精确优先，其次忽略大小写包含）。
        const QString targetName = obj["p7"].toString().trimmed();
        if (!targetName.isEmpty()) {
            int exact = -1, fuzzy = -1;
            const QString want = targetName.toLower();
            for (int i = 0; i < m_pluginList.size(); ++i) {
                const PluginInfo &p = m_pluginList[i];
                const QStringList names{p.name, p.id, QFileInfo(p.path).fileName()};
                for (const QString &nm : names) {
                    if (nm.isEmpty()) continue;
                    if (nm.compare(want, Qt::CaseInsensitive) == 0) { exact = i; break; }
                    if (fuzzy < 0 && nm.toLower().contains(want)) fuzzy = i;
                }
                if (exact >= 0) break;
            }
            index = exact >= 0 ? exact : fuzzy;
            if (index < 0) {
                // 再试试直接给了路径 / uuid
                const QString normPath = subTextReplace(
                    QDir(m_dir).absoluteFilePath(targetName), QCoreApplication::applicationDirPath()+"/","");
                index = pluginPage->findPluginIndex(targetName);
                if (index < 0) index = pluginPage->findPluginIndex(normPath);
            }
            if (index < 0) {
                QStringList names;
                for (const PluginInfo &p : std::as_const(m_pluginList))
                    if (!p.name.isEmpty()) names << p.name;
                return QStringLiteral("找不到插件「%1」（p7 填插件列表里的名字/关键字）。已载入的插件：%2")
                           .arg(targetName, names.mid(0, 40).join(QStringLiteral("、")));
            }
        }
        if (index == -1)
            return QStringLiteral("当前插件未载入 不能测试（先调 LoadPlugin）"
                                  "—— 要测别的已载入插件，填 p7=插件名（如 点歌）");

        // 停用状态就别让人猜：直接开（并写回 config.json），on_enable 也顺手跑一遍
        bool autoEnabled = false;
        if (!m_pluginList[index].enabled) {
            m_pluginList[index].enabled = true;
            pluginPage->Enabled_Plugin(m_pluginList[index]);   // 内含 owner 标记 + on_enable
            pluginPage->savePlugins();
            autoEnabled = true;
            AppendEventLog(QStringLiteral("[测试插件]%1 原本 enabled=false，已自动开启").arg(m_pluginList[index].name));
        }

        // p1 可以写多行 = 连续发多条消息（同一个用户、同一个群，插件实例也是同一个 → 状态机才测得动）
        QString raw = obj["p1"].toString();
        raw.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        raw.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        QStringList rounds;
        for (const QString &ln : raw.split(QLatin1Char('\n')))
            if (!ln.trimmed().isEmpty()) rounds << ln.trimmed();
        if (rounds.isEmpty())
            return "参数 p1（要测的那句指令）是空的，比如「签到」「点歌 晴天」；要多轮就一行一句（最多 20 行）";
        if (rounds.size() > 20) rounds = rounds.mid(0, 20);

        // 发送者 / 群 / 权限 / 昵称 都能换 —— 狼人杀、猜词这类「开始、A 猜、B 猜」必须换人；
        // 只给管理员用的指令也要能把权限调高/调低才测得到。
        const QString userArg  = obj["p2"].toString().trimmed();
        const QString groupArg = obj["p3"].toString().trimmed();
        const QString roleArg  = obj["p4"].toString().trimmed();
        const QString nickArg  = obj["p5"].toString().trimmed();
        const QString typeArg  = obj["p6"].toString().trimmed();

        MessageEvent base;
        // 必须是真实在线 bot 的 appid：插件里 api.add_timer / 发消息都要过 API 入口的在线检查，
        // 写死的 10020001 会被直接拦成 {"msg":"bot不在线"}，定时器登记不上。
        base.appid       = pickOnlineAppid();
        base.type        = 0;                                   // 0 = 群消息
        base.groupId     = groupArg.isEmpty() ? QStringLiteral("TEST_GROUP_OPENID") : groupArg;
        base.user        = userArg.isEmpty() ? QString(32, QChar('0')) : userArg;
        base.user_int    = 1;
        base.at_you      = true;
        base.nickname    = nickArg.isEmpty() ? QStringLiteral("插件测试") : nickArg;
        base.member_role = 1;                                   // 默认超管：只给管理员用的指令也能测到
        if (!roleArg.isEmpty()) {
            bool ok = false;
            const int r = roleArg.toInt(&ok);
            if (ok) base.member_role = r;
        }
        base.msgType = typeArg.isEmpty() ? QStringLiteral("GROUP_AT_MESSAGE_CREATE") : typeArg;

        QStringList blocks;
        int roundNo = 0;
        for (const QString &rawLine : std::as_const(rounds)) {
            ++roundNo;
            QString text = rawLine;
            QString lineUser;
            // 多轮里换人：行首写 `u:openid 正文`（狼人杀「A 猜 / B 猜」这种必须换发送者）
            if (text.startsWith(QLatin1String("u:"), Qt::CaseInsensitive)) {
                const int sp = text.indexOf(QLatin1Char(' '));
                if (sp > 2) {
                    lineUser = text.mid(2, sp - 2).trimmed();
                    text = text.mid(sp + 1).trimmed();
                }
            }
            MessageEvent ev = base;
            if (!lineUser.isEmpty()) ev.user = lineUser;
            ev.msg = text;

            int hitType = -1;
            QString hitKey, hitFun;
            const int gate = toolGateBegin();
            ev.msgId = toolGateMsgId(gate, QStringLiteral("TEST_MSGID_%1").arg(roundNo));

            QString out, err;
            const int rc = pluginPage->invokePluginText(index, ev, out, err, &hitType, &hitKey, &hitFun);
            if (rc < 0) {
                toolGateEnd(gate);
                blocks << QStringLiteral("第 %1 轮「%2」：没跑起来 —— %3").arg(roundNo).arg(text, err);
                continue;
            }
            const QStringList got = waitGateUi(gate, rc == 0 ? 300 : 2500, rc == 0 ? 120 : 400);
            toolGateEnd(gate);

            // 合并：同步返回值在前，被扣下的消息按顺序补在后面（去重；按钮标签 #b:# 去掉，AI 拿着没用）
            QStringList lines;
            auto pushLine = [&lines](const QString &rawLine) {
                QString v = rawLine;
                while (v.contains(QStringLiteral("#b:#"))) {          // 去掉 `#b:#{...}#b:#`
                    const int a = v.indexOf(QStringLiteral("#b:#"));
                    const int b = v.indexOf(QStringLiteral("#b:#"), a + 4);
                    if (b < 0) { v.remove(a, 4); continue; }
                    v.remove(a, b + 4 - a);
                }
                v = v.trimmed();
                if (v.isEmpty() || lines.contains(v)) return;
                lines.append(v);
            };
            if (rc == 0) pushLine(out);
            for (const QString &t : std::as_const(got)) pushLine(t);

            // 命中了哪条 —— 以前返回值空的时候分不清「没命中」还是「命中了但 handler 返回空」
            QString head;
            if (hitType < 0)
                head = QStringLiteral("第 %1 轮「%2」→ 走的是老式入口（插件没注册规则），fun=%3，")
                           .arg(roundNo).arg(text, hitFun);
            else
                head = QStringLiteral("第 %1 轮「%2」→ 命中 %3「%4」，fun=%5，")
                           .arg(roundNo).arg(text, matchTypeCn(hitType), hitKey, hitFun);

            if (lines.isEmpty())
                blocks << head + QStringLiteral("执行完了但**没有任何输出**（既没 return 文本、也没发消息）");
            else
                blocks << head + QStringLiteral("%1 条输出：\n  · %2")
                                      .arg(lines.size())
                                      .arg(lines.join(QStringLiteral("\n  · ")));
        }

        // 用的是假 appid 时先说清楚：否则插件里 add_timer / 发消息 一律被 API 入口拦成「bot不在线」
        const QString appidNote =
            (base.appid == 10020001)
                ? QStringLiteral("（⚠ 当前没有在线的 bot，本次用的是假 appid 10020001 —— "
                                 "插件里 api.add_timer / 发消息这类要过在线检查的操作会报「bot不在线」；"
                                 "登一个 bot 再测就正常）\n\n")
                : QString();

        return appidNote
               + (autoEnabled ? QStringLiteral("（检测到该插件在 config.json 里 enabled=false，已自动开启并跑 on_enable）\n\n")
                              : QString())
               + blocks.join(QStringLiteral("\n\n"));
    } else if(tool_name == "run_python"){
        QString py_code = obj["p1"].toString();
        if (py_code.trimmed().isEmpty()) return "参数 p1（要跑的代码）是空的";
        if (!confirmCommandExecution(model,py_code, this)) {
            return "管理员阻止了本次 py_code 的执行 可能误点 或者代码可能危害系统";
        }
        QString wd = obj["p2"].toString().trimmed();
        if (wd.isEmpty()) wd = m_dir;
        else if (!QDir::isAbsolutePath(wd)) wd = QDir(m_dir).filePath(wd);

        bool ok = true;
        const QString out = pyRunIn(py_code, wd, nullptr, &ok);
        if (out.trimmed().isEmpty())
            return ok ? QStringLiteral("跑完了，但没有任何输出（要看来什么就 print 出来）")
                      : QStringLiteral("执行失败，而且连堆栈都没拿到");
        return (ok ? QStringLiteral("运行结果：\n") : QStringLiteral("执行出错（堆栈里的行号对应你给的代码）：\n")) + out;
    }
    else if (tool_name == "read_log") {
        // ---------- 读日志：框架事件日志 + 插件运行时输出（print / traceback）----------
        const QString kw = obj["p1"].toString().trimmed();
        int n = obj["p2"].toInt();
        if (n <= 0) n = 80;
        n = qBound(1, n, 500);
        const QString src = obj["p3"].toString().trimmed().toLower();

        const bool wantEvent = src.isEmpty() || src == QLatin1String("all")
                               || src.contains(QLatin1String("event")) || src.contains(QStringLiteral("事件"));
        const bool wantPrint = src.isEmpty() || src == QLatin1String("all")
                               || src.contains(QLatin1String("print")) || src.contains(QStringLiteral("运行"));

        QStringList parts;
        if (wantEvent) {
            int total = 0;
            const QString body = aiEventLogTail(kw, n, &total);
            parts << QStringLiteral("== 框架事件日志（命中 %1 条，取最近 %2 条）==\n%3")
                         .arg(total).arg(qMin(total, n))
                         .arg(body.isEmpty() ? QStringLiteral("（没有。载入失败、Python 报错、发不出去都在这里）")
                                             : body);
        }
        if (wantPrint) {
            int total = 0;
            const QString body = aiLogTail(kw, n, &total);
            parts << QStringLiteral("== 插件运行时输出（print / traceback，命中 %1 条）==\n%2")
                         .arg(total)
                         .arg(body.isEmpty()
                                  ? QStringLiteral("（没有。插件里的 print 和异常堆栈都会记到这里，"
                                                   "但只记「载入插件之后」的，重启前的没了）")
                                  : body);
        }
        QString body = parts.join(QStringLiteral("\n\n"));
        if (body.size() > 40000) body = body.right(40000) + QStringLiteral("\n…（太长，只留最后 40000 字）");
        return body;
    }
    else if (tool_name == "sqlite") {
        // ---------- 查 sqlite 库：直接看表结构 / 数据，不用写代码 ----------
        const QString relDb = obj["p1"].toString().trimmed();
        const QString sql   = obj["p2"].toString().trimmed();
        int lim             = obj["p3"].toInt();
        if (relDb.isEmpty()) return "错误：库路径不能为空 (p1)";
        if (sql.isEmpty())   return "错误：SQL 不能为空 (p2)；想看表结构就写 .tables 或 .schema";
        if (lim <= 0) lim = 30;
        lim = qBound(1, lim, 500);

        // 相对路径两个基准都试：① 插件目录（AI 眼里的「当前项目」）
        //                     ② exe 目录（插件**真实运行时**的 cwd —— sqlite3.connect("x.db") 就落这儿）
        // 以前只认插件目录，于是 run_python 建的库在这里永远找不到（2026-12-10 用户踩到）。
        QString absDb;
        if (QDir::isAbsolutePath(relDb)) {
            absDb = relDb;
        } else {
            const QString inPlugin = QDir(m_dir).filePath(relDb);
            const QString inExe    = QDir(QCoreApplication::applicationDirPath()).filePath(relDb);
            if (QFileInfo::exists(inPlugin))      absDb = inPlugin;
            else if (QFileInfo::exists(inExe))    absDb = inExe;
            else if (QFileInfo::exists(relDb))    absDb = relDb;
        }
        if (absDb.isEmpty())
            return QStringLiteral("错误：库文件不存在：%1（要给 .db/.sqlite 文件本身，别给目录）。\n"
                                  "按插件目录找过：%2\n按 exe 目录找过：%3")
                .arg(relDb, QDir(m_dir).filePath(relDb),
                     QDir(QCoreApplication::applicationDirPath()).filePath(relDb));

        const QString code = QStringLiteral(
            "import sqlite3, base64\n"
            "_db = base64.b64decode(\"%1\").decode(\"utf-8\")\n"
            "_sql = base64.b64decode(\"%2\").decode(\"utf-8\").strip()\n"
            "_lim = %3\n"
            "_con = None\n"
            "try:\n"
            "    _con = sqlite3.connect(_db)\n"
            "    _cur = _con.cursor()\n"
            "    if _sql.startswith(\".\"):\n"
            "        if _sql in (\".tables\", \".table\", \".tab\"):\n"
            "            _rows = _cur.execute(\"SELECT name FROM sqlite_master WHERE type in ('table','view') ORDER BY name\").fetchall()\n"
            "            print(\"表/视图 %d 个：\" % len(_rows))\n"
            "            for _r in _rows: print(\"  \" + str(_r[0]))\n"
            "        else:\n"
            "            _rows = _cur.execute(\"SELECT name FROM sqlite_master WHERE type='table' ORDER BY name\").fetchall()\n"
            "            for _r in _rows:\n"
            "                _n = _r[0]\n"
            "                print(\"== %s ==\" % _n)\n"
            "                for _c in _cur.execute(\"PRAGMA table_info('%s')\" % _n).fetchall():\n"
            "                    print(\"   %s %s%s\" % (_c[1], _c[2], \" NOT NULL\" if _c[3] else \"\"))\n"
            "                _cnt = _cur.execute(\"SELECT COUNT(*) FROM '%s'\" % _n).fetchone()[0]\n"
            "                print(\"   (%d 行)\" % _cnt)\n"
            "    else:\n"
            "        _cur.execute(_sql)\n"
            "        if _cur.description:\n"
            "            _cols = [d[0] for d in _cur.description]\n"
            "            _rows = _cur.fetchmany(_lim)\n"
            "            print(\" | \".join(_cols))\n"
            "            print(\"-\" * 40)\n"
            "            for _r in _rows:\n"
            "                print(\" | \".join(\"\" if _v is None else str(_v) for _v in _r))\n"
            "            print(\"(%d 行，最多显示 %d)\" % (len(_rows), _lim))\n"
            "        else:\n"
            "            _con.commit()\n"
            "            print(\"执行成功，影响 %d 行\" % _cur.rowcount)\n"
            "except Exception as _e:\n"
            "    print(\"SQLite 出错：%s\" % _e)\n"
            "finally:\n"
            "    try:\n"
            "        if _con is not None: _con.close()\n"
            "    except Exception:\n"
            "        pass\n")
            .arg(aiB64(absDb), aiB64(sql)).arg(lim);
        QString body = pyRunIn(code, m_dir, nullptr);
        return QStringLiteral("库：%1\n%2").arg(absDb, body);
    }
    else if (tool_name == "w_files") {
        // ---------- 一次写多个文件：p1 = JSON 数组 [{"path":"a.py","content":"..."}] ----------
        const QString payload = obj["p1"].toString();
        QJsonParseError perr;
        const QJsonDocument jd = QJsonDocument::fromJson(payload.toUtf8(), &perr);
        if (perr.error != QJsonParseError::NoError || !jd.isArray())
            return QStringLiteral("错误：p1 要传 JSON 数组，形如 [{\"path\":\"main.py\",\"content\":\"...\"}, ...]；"
                                  "单个文件用 w_file。解析失败：%1").arg(perr.errorString());
        const QJsonArray arr = jd.array();
        if (arr.isEmpty()) return "错误：数组是空的，没有要写的文件";

        QStringList okList, badList;
        for (const QJsonValue &v : arr) {
            if (!v.isObject()) { badList << QStringLiteral("（有一项不是对象，已跳过）"); continue; }
            const QJsonObject it = v.toObject();
            QString rel = it.value("path").toString().trimmed();
            if (rel.isEmpty()) rel = it.value("file").toString().trimmed();
            if (rel.isEmpty()) rel = it.value("filename").toString().trimmed();
            const QString cont = it.value("content").toString();
            if (rel.isEmpty()) { badList << QStringLiteral("（有一项缺 path，已跳过）"); continue; }

            const QString abs = QDir(m_dir).filePath(rel);
            QDir().mkpath(QFileInfo(abs).absolutePath());
            QString werr;
            qint64 n = 0;
            if (!writeTextFileChecked(abs, cont, false, &werr, &n)) {
                badList << QStringLiteral("%1：写失败（%2）").arg(rel, werr);
                continue;
            }
            okList << QStringLiteral("%1（%2 字节）").arg(rel).arg(n);
        }

        QStringList out;
        if (!okList.isEmpty())
            out << QStringLiteral("写入成功 %1 个文件：\n  %2").arg(okList.size())
                       .arg(okList.join(QStringLiteral("\n  ")));
        if (!badList.isEmpty())
            out << QStringLiteral("⚠ %1 个没写成：\n  %2").arg(badList.size())
                       .arg(badList.join(QStringLiteral("\n  ")));
        return out.join(QStringLiteral("\n"));
    }
    else if (tool_name == "pycheck") {
        // ---------- 整个目录做一次语法检查（比逐个 run_python 稳，也不会漏文件）----------
        const QString sub = obj["p1"].toString().trimmed();
        QDir root(sub.isEmpty() ? m_dir : QDir(m_dir).filePath(sub));
        if (!root.exists()) return "错误：目录不存在：" + (sub.isEmpty() ? QStringLiteral("当前插件目录") : sub);

        QStringList rels, abss;
        std::function<void(const QString &)> walk = [&](const QString &d) {
            const QFileInfoList infos = QDir(d).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot,
                                                              QDir::DirsFirst | QDir::Name);
            for (const QFileInfo &fi : infos) {
                if (fi.isDir()) {
                    const QString n = fi.fileName();
                    if (n == QLatin1String(".git") || n == QLatin1String("__pycache__")
                        || n == QLatin1String("node_modules") || n == QLatin1String(".idea")
                        || n == QLatin1String("build") || n == QLatin1String(".vscode"))
                        continue;
                    walk(fi.absoluteFilePath());
                    continue;
                }
                if (!fi.fileName().endsWith(QLatin1String(".py"), Qt::CaseInsensitive)) continue;
                rels << QDir(m_dir).relativeFilePath(fi.absoluteFilePath());
                abss << fi.absoluteFilePath();
            }
        };
        walk(root.absolutePath());
        if (rels.isEmpty()) return "（这个目录里没有 .py 文件）";

        QJsonArray pairs;
        for (int i = 0; i < rels.size(); ++i) {
            QJsonObject o;
            o["rel"] = rels.at(i);
            o["abs"] = abss.at(i);
            pairs.append(o);
        }
        const QString payload = QString::fromUtf8(QJsonDocument(pairs).toJson(QJsonDocument::Compact));

        const QString code = QStringLiteral(
            "import json, base64\n"
            "_files = json.loads(base64.b64decode(\"%1\").decode(\"utf-8\"))\n"
            "_bad = 0\n"
            "for _f in _files:\n"
            "    try:\n"
            "        with open(_f[\"abs\"], \"rb\") as _h:\n"
            "            _src = _h.read()\n"
            "        compile(_src, _f[\"rel\"], \"exec\")\n"
            "    except SyntaxError as _e:\n"
            "        _bad += 1\n"
            "        print(\"%s:%s: %s\" % (_f[\"rel\"], _e.lineno, _e.msg))\n"
            "        if _e.text:\n"
            "            print(\"    \" + _e.text.rstrip())\n"
            "    except Exception as _e:\n"
            "        _bad += 1\n"
            "        print(\"%s: %s\" % (_f[\"rel\"], _e))\n"
            "print(\"共 %d 个 py 文件，%s\" % (len(_files), \"全部语法 OK\" if _bad == 0 else (\"%d 个有问题\" % _bad)))\n")
            .arg(aiB64(payload));
        return pyRunIn(code, m_dir, nullptr);
    }
    else if (tool_name == "cmd_conflicts") {
        // ---------- 现有插件都注册了哪些指令（做新指令前先查，免得两个插件抢同一句）----------
        const QString kw = obj["p1"].toString().trimmed();
        QStringList lines;
        int pluginCount = 0;
        {
            py::gil_scoped_acquire gil;
            for (const PluginInfo &p : std::as_const(m_pluginList)) {
                if (p.name.isEmpty()) continue;
                const bool anyRules = (p.type == 0 ? !p.python.rules.isEmpty()
                                       : p.type == 3 ? !p.js.rules.isEmpty()
                                                     : !p.DLL.rules.isEmpty());
                if (!anyRules) continue;
                ++pluginCount;
                auto add = [&](int t, const QString &k, const QString &nk, int role) {
                    if (!kw.isEmpty() && !k.contains(kw, Qt::CaseInsensitive)) return;
                    lines << QStringLiteral("%1  %2「%3」%4%5")
                                 .arg(p.name, matchTypeCn(t), k,
                                      nk.isEmpty() ? QString() : QStringLiteral(" (已改名为「%1」)").arg(nk),
                                      role == kRuleRoleOff ? QStringLiteral("  ⚠ 已禁用") : QString());
                };
                if (p.type == 0)
                    for (const Rule &r : std::as_const(p.python.rules)) add(static_cast<int>(r.type), r.key, r.newKey, r.role);
                else if (p.type == 3)
                    for (const Rule_js &r : std::as_const(p.js.rules)) add(static_cast<int>(r.type), r.key, r.newKey, r.role);
                else
                    for (const Rule_Dll &r : std::as_const(p.DLL.rules)) add(static_cast<int>(r.type), r.key, r.newKey, r.role);
            }
        }
        if (lines.isEmpty())
            return kw.isEmpty() ? QStringLiteral("（没有任何插件登记指令）")
                                : QStringLiteral("没有插件用到含「%1」的指令名，放心用").arg(kw);
        return QStringLiteral("%1 个插件共有 %2 条指令%3：\n%4")
            .arg(pluginCount).arg(lines.size())
            .arg(kw.isEmpty() ? QString() : QStringLiteral("（筛过「%1」）").arg(kw))
            .arg(lines.join(QLatin1Char('\n')));
    }
    else if (tool_name == "snapshot") {
        // ---------- 手动打一个快照（改大文件前先存一份，改坏了能回滚）----------
        const QString why = obj["p1"].toString().trimmed();
        makeBackup(why.isEmpty() ? QStringLiteral("手动快照") : why, false);
        const QFileInfoList ds = QDir(backupsRoot(m_dir)).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot,
                                                                       QDir::Name);
        if (ds.isEmpty()) return "错误：快照没建成（备份目录是空的），看一眼事件日志";
        return QStringLiteral("已快照：%1\n（左栏「🗂 代码备份」里可以对比当前 / 回滚；共 %2 版）")
            .arg(ds.last().fileName()).arg(ds.size());
    }
    else if (tool_name == "text_width") {
        // ---------- 排版宽度预估：手机群聊卡片里会不会折行 ----------
        const QString text = obj["p1"].toString();
        int wrapPx = obj["p2"].toInt();
        if (wrapPx <= 0) wrapPx = 300;
        if (text.isEmpty()) return "错误：要算的文本不能为空 (p1)";

        // 14 号字：半角约 7px、全角约 14px；按钮 [文字]() 后面还有个 +2 箭头位（约 14px）
        auto pxOf = [](const QString &s) -> int {
            int w = 0;
            for (const QChar &c : s) {
                const ushort u = c.unicode();
                const bool wide = (u >= 0x1100 && u <= 0x115F) || (u >= 0x2E80 && u <= 0xA4CF)
                                  || (u >= 0xAC00 && u <= 0xD7A3) || (u >= 0xF900 && u <= 0xFAFF)
                                  || (u >= 0xFE30 && u <= 0xFE6F) || (u >= 0xFF00 && u <= 0xFF60)
                                  || (u >= 0xFFE0 && u <= 0xFFE6);
                w += wide ? 14 : 7;
            }
            return w;
        };

        const QRegularExpression chipRe(QStringLiteral("\\[([^\\[\\]\\n]{1,40})\\]\\(\\)"));
        const QStringList rawLines = text.split(QLatin1Char('\n'));

        QStringList reports;
        int totalRows = 0;
        for (int i = 0; i < rawLines.size(); ++i) {
            const QString &ln = rawLines.at(i);
            if (ln.trimmed().isEmpty()) { reports << QStringLiteral("第 %1 行：空行").arg(i + 1); continue; }

            // 按钮当成一个整体：文字 + 箭头位 + 两侧内边距，不参与按字折行
            int w = 0;
            QString rest = ln;
            int btn = 0;
            QRegularExpressionMatch m;
            while ((m = chipRe.match(rest)).hasMatch()) {
                w += pxOf(rest.left(m.capturedStart()));
                w += pxOf(m.captured(1)) + 24;      // 按钮：文字 + 箭头 + 内边距
                ++btn;
                rest = rest.mid(m.capturedEnd());
            }
            w += pxOf(rest);

            const int rows = qMax(1, (w + wrapPx - 1) / wrapPx);
            totalRows += rows;
            reports << QStringLiteral("第 %1 行：约 %2px → %3 行%4%5")
                           .arg(i + 1).arg(w).arg(rows)
                           .arg(btn > 0 ? QStringLiteral("（%1 个按钮）").arg(btn) : QString())
                           .arg(w > wrapPx ? QStringLiteral("  ⚠ 超宽，手机上会折") : QString());
        }
        reports << QStringLiteral("合计约 %1 行（按每行 %2px 估；实际还受字体/机型影响，留 10% 余量）")
                       .arg(totalRows).arg(wrapPx);
        return reports.join(QLatin1Char('\n'));
    }
    else if (tool_name == "run_timer") {
        // ---------- 定时任务：列出来 / 立刻跑一次（把「等到点」缩成 0 秒）----------
        if (!schedule) return "错误：调度器还没就绪";
        const QString path = subTextReplace(m_dir, QCoreApplication::applicationDirPath()+"/","");
        const int index = pluginPage->findPluginIndex(path);
        QString needleName, needleUuid, ownerTag;
        if (index != -1) {
            needleName = m_pluginList[index].name;
            needleUuid = m_pluginList[index].uuid;
            // ⚠ owner 记的是**插件名**，不是 uuid：PluginInfo::uuid 是每次加载新生成的 QUuid，
            //    进程一重启就换一串 —— 拿它当归属标记，老任务永远认不回来（timerB 认不到就是这个）。
            ownerTag = needleName.isEmpty() ? needleUuid : needleName;
        }
        const QString kw = obj["p1"].toString().trimmed();

        struct Hit { int appid; ScheduleTask task; bool orphan; };
        QList<Hit> hits;
        for (auto it = schedule->tasksMap.cbegin(); it != schedule->tasksMap.cend(); ++it) {
            for (const ScheduleTask &t : it.value()) {
                const bool mine = (!ownerTag.isEmpty() && (t.owner == ownerTag || t.owner == needleUuid))
                                  || (!needleName.isEmpty()
                                          && (t.replyContent.contains(needleName) || t.remark.contains(needleName)))
                                  || (!needleUuid.isEmpty() && t.replyContent.contains(needleUuid));
                // 认不到归属的**不再直接丢掉**：以前 continue 掉，用户看到的就是「没找到定时任务」，
                // 可任务明明在库里（只是 owner 没打上 / 是加 owner 之前的老任务）。现在照样列，
                // 标「归属未确认」，序号也照样能立刻执行 —— 定时器类插件至少测得动。
                if (!kw.isEmpty() && !t.remark.contains(kw, Qt::CaseInsensitive)
                    && !t.replyContent.contains(kw, Qt::CaseInsensitive))
                    continue;
                hits << Hit{it.key(), t, index != -1 && !mine};
            }
        }

        if (hits.isEmpty()) {
            return QStringLiteral("没找到定时任务（插件=%1，owner 标记=%2，appid 范围=%3）。\n"
                                  "可能原因：① 插件还没调过 api.add_timer；② 任务登记在别的 appid 下，"
                                  "而当前机器人列表里没有它；③ 带关键字（p1）筛太窄 —— p1 留空看全部。")
                .arg(needleName.isEmpty() ? QStringLiteral("(未载入)") : needleName,
                     ownerTag.isEmpty() ? QStringLiteral("(无)") : ownerTag,
                     QStringLiteral("全部"));
        }

        QStringList out;
        for (int i = 0; i < hits.size(); ++i) {
            const Hit &h = hits.at(i);
            out << QStringLiteral("%1. 备注「%2」 appid=%3 已执行 %4 次%5%6")
                       .arg(i + 1)
                       .arg(h.task.remark.isEmpty() ? QStringLiteral("(无)") : h.task.remark)
                       .arg(h.appid)
                       .arg(h.task.jis)
                       .arg(h.task.executeCount < 0 ? QStringLiteral("（无限次）")
                                                    : QStringLiteral(" / 计划 %1 次").arg(h.task.executeCount))
                       .arg(h.orphan ? QStringLiteral("  ⚠ 归属未确认（owner 没打上，可能是旧任务）")
                                     : QString());
        }

        // p1 是序号（纯数字且命中）→ 立刻执行那一条
        bool isNo = false;
        const int want = kw.toInt(&isNo);
        if (isNo && want >= 1 && want <= hits.size()) {
            const Hit &h = hits.at(want - 1);
            QString code = h.task.replyContent;
            if (code.startsWith(QLatin1String("#python"))) code = code.mid(7);
            code = code.trimmed();
            if (code.isEmpty()) return QStringLiteral("这条任务是「纯文本推送」，没有 python 代码可跑");

            MessageEvent ev;
            // 任务自己的 appid 优先；没有就用真实在线 bot（pickOnlineAppid 找不到会回 10020001）
            ev.appid    = h.appid > 0 ? h.appid : pickOnlineAppid();
            ev.type     = 0;
            ev.groupId  = QStringLiteral("TEST_GROUP_OPENID");
            ev.user     = QString(32, QChar('0'));
            ev.user_int = 1;
            ev.msg      = QStringLiteral("（定时任务测试）");
            ev.nickname = QStringLiteral("插件测试");

            bool ok = true;
            const QString res = pyRunIn(code, m_dir, &ev, &ok);
            out << QStringLiteral("\n== 立刻执行第 %1 条（%2）==\n%3")
                       .arg(want)
                       .arg(ok ? QStringLiteral("没抛异常") : QStringLiteral("抛异常了，见下面堆栈"))
                       .arg(res.trimmed().isEmpty() ? QStringLiteral("（没有任何输出）") : res);
        } else if (!kw.isEmpty() && !isNo) {
            out << QStringLiteral("\n（p1 传序号 1、2… 就会立刻执行那一条；现在是按关键字「%1」筛的）").arg(kw);
        }

        if (index == -1) out << QStringLiteral("\n（本插件没载入，列的是调度器里全部任务）");
        else out << QStringLiteral("\n（认领顺序：owner=插件名 → 代码/备注里含插件名 → 旧任务。"
                                   "标⚠的是三条都没命中、但确实存在库里的任务）");
        return out.join(QLatin1Char('\n'));
    }
    else if (tool_name == "manage_timer" || tool_name == "manage_qa") {
        // ---------- 定时/订阅任务（manage_timer）& 问答规则（manage_qa）管理：按 appid 增删改查 ----------
        const bool isTimer = (tool_name == QLatin1String("manage_timer"));
        const QString act = obj.value(QStringLiteral("p1")).toVariant().toString().trimmed();
        const int appid = argInt(obj, QStringLiteral("p2"), 0);
        const QString key = obj.value(QStringLiteral("p3")).toVariant().toString().trimmed();
        QJsonValue fv = obj.value(QStringLiteral("p4"));
        if (fv.isUndefined() || fv.isNull() || (fv.isString() && fv.toString().trimmed().isEmpty())) {
            const QStringList fkeys = QStringList() << QStringLiteral("fields") << QStringLiteral("data")
                                                    << QStringLiteral("json") << QStringLiteral("task")
                                                    << QStringLiteral("rule") << QStringLiteral("config");
            for (const QString &k : fkeys) {
                const QJsonValue v = obj.value(k);
                if (v.isObject() || v.isArray()) { fv = v; break; }
            }
        }
        QString fields;
        if (fv.isObject())
            fields = QString::fromUtf8(QJsonDocument(fv.toObject()).toJson(QJsonDocument::Compact));
        else if (fv.isArray())
            fields = QString::fromUtf8(QJsonDocument(fv.toArray()).toJson(QJsonDocument::Compact));
        else
            fields = fv.toVariant().toString();
        if (isTimer) {
            if (!schedule) return QStringLiteral("错误：调度器还没就绪");
            result = schedule->aiManageTasks(act, appid, key, fields);
        } else {
            if (!::keyword) return QStringLiteral("错误：问答规则模块还没就绪");
            result = ::keyword->aiManageRules(act, appid, key, fields);
        }
    }
    else if(tool_name == "getFunctionCode"){
        QString pyfile_name = obj["p1"].toString();
        QString myfun =  obj["p2"].toString();
        QString myclass =  obj["p3"].toString();
        if(pyfile_name.isEmpty()) return "参数1路径为空";
        pyfile_name = m_dir+pyfile_name;
        return getFunctionCode(pyfile_name,myfun,!myclass.isEmpty(),myclass);
    }
    else if(tool_name == "replaceFunction"){
        QString pyfile_name = obj["p1"].toString();
        QString myfun =  obj["p2"].toString();
        QString py_code = obj["p3"].toString();
        QString myclass =  obj["p4"].toString();
        if(pyfile_name.isEmpty()) return "参数1路径为空";
        pyfile_name = m_dir+pyfile_name;
        // 改之前的原文留着，最后算行级 diff
        const QString oldText = readAllTextUtf8(pyfile_name);
        // 1. 创建备份
        QString backupPath = pyfile_name + ".tmp";
        if (QFile::exists(backupPath)) QFile::remove(backupPath);
        if (!QFile::copy(pyfile_name, backupPath)) {
            return "无法创建备份文件: " + backupPath;
        }

        // 2. 在备份上执行替换
        QString err;
        bool ok = replaceFunction(backupPath, myfun, py_code, !myclass.isEmpty(), myclass,&err);
        if (!ok) {
            QFile::remove(backupPath);
            return "替换失败 可能寻找函数语法错误 请使用其他工具替换 正确使用方法 参数1 py文件名 参数2 函数名 参数3 替换到的函数 参数4 类名(如果有)";
        }

        // 3. 语法检查（尝试多种编码）
        QString script = QString(
                             "import sys, ast\n"
                             "def check_syntax(filename):\n"
                             "    encodings = ['utf-8', 'gbk', 'gb2312', 'latin-1']\n"
                             "    content = None\n"
                             "    for enc in encodings:\n"
                             "        try:\n"
                             "            with open(filename, 'r', encoding=enc) as f:\n"
                             "                content = f.read()\n"
                             "            break\n"
                             "        except UnicodeDecodeError:\n"
                             "            continue\n"
                             "    if content is None:\n"
                             "        print('Error: Cannot decode file with known encodings')\n"
                             "        return\n"
                             "    try:\n"
                             "        ast.parse(content)\n"
                             "        print('SYNTAX_OK')\n"
                             "    except SyntaxError as e:\n"
                             "        print(f'SyntaxError: {e}')\n"
                             "    except Exception as e:\n"
                             "        print(f'Error: {e}')\n"
                             "check_syntax(r'%1')\n"
                             ).arg(backupPath);

        QString result = python_code(script);
        if (result.contains("SYNTAX_OK")) {
            // 4. 语法通过，覆盖原文件
            if (!QFile::remove(pyfile_name)) {
                if (!QFile::rename(backupPath, pyfile_name)) {
                    return "替换成功但无法覆盖原文件，请检查权限，备份保留在 " + backupPath;
                }
            } else {
                if (!QFile::rename(backupPath, pyfile_name)) {
                    return "替换成功但无法重命名备份为原文件，备份位于 " + backupPath;
                }
            }
            QFile::remove(backupPath);
            const QString afterText = readAllTextUtf8(pyfile_name);
            buildLineDiff(oldText, afterText, &m_diffHtml, &m_diffStat);
            // 按函数名替换同样可能切碎结构（比如一个函数被换了定义、别的函数跟着丢）
            return QStringLiteral("替换成功 语法检查通过") + changeBrief(m_diffStat, oldText, afterText);
        } else {
            // 5. 语法不通过，删除备份，保留原文件
            QFile::remove(backupPath);
            return "替换后语法检查 不通过 返回：" + result + "\n本次文件未替换 请更新数据后尝试";
        }
    }
    else if(tool_name == "pypip")
    {

        QString pythonExe = QCoreApplication::applicationDirPath() + "/python3.14t.exe"; //绝对路径 防止跑去跑系统的
        QString cmdLine = QString("cmd /c start \"pip install\" cmd /k \"echo 欢迎使用插件依赖安装工具 & echo 提示： "
                          "& echo   - \"Requirement already satisfied\" 表示库已存在，无需重复下载 "
                          "& echo   - \"Successfully installed\" 表示新库安装成功 "
                          "& echo. & \"%1\" -m pip install -r \"%2\" & echo. & echo 安装完成，请检查上述输出，然后关闭此窗口.\"")
                      .arg(pythonExe,m_dir+"requirements.txt");

        QProcess::startDetached(cmdLine);
        return "由于下载是异步 这里不返回结果 请继续执行 如果你要查看结果 需要 执行 cmd 命令 查看";
    }

    else if(tool_name == "loadimg")
    {
        // 图片本体由调用方（工具结果回填处）以 image_url 追加进上下文，
        // 这里只回一句状态，免得模型以为没加载
        return "图片已载入上下文，直接看图上内容回答。";
    }

    else {
        result = "错误：未知的工具名称 " + tool_name;
    }

    return result;
}

bool matchRule(const Rule &rule, const MessageEvent &ev, int role, const QString &newKey) ;

QString onMessageReceived2(const MessageEvent &msg,int i) {

    try {
        py::gil_scoped_acquire gil;

        QString reply;
        // 1. 优先按规则匹配
        for (const Rule &rule : std::as_const(m_pluginList[i].python.rules)) {
            if (matchRule(rule, msg,1,rule.newKey)) {
                // 调用规则对应的函数
                py::object ret = rule.function(msg);
                if (!ret.is_none() && py::isinstance<py::str>(ret)) {
                    if(reply.isEmpty())
                        reply = QString::fromStdString(py::str(ret).cast<std::string>());
                    else
                        reply += "\n" + QString::fromStdString(py::str(ret).cast<std::string>());
                }
            }
        }

        return reply;


    } catch (const std::exception &e) {
        return "[Python] " + m_pluginList[i].name + " 错误: " + e.what();
    } catch (...) {
        return "[Python] " + m_pluginList[i].name + " 未知错误";
    }

}

// 按偏好名挑一个模型：优先精确同名，其次名字里带画图关键词的，最后第一个
static void fillModelCombo(QComboBox *cb, const QList<ModelData> &list,
                           const QString &prefer, bool guessDraw)
{
    if (!cb) return;
    QSignalBlocker block(cb);          // 填充过程别触发 currentTextChanged 去覆盖配置
    cb->clear();
    for (const auto &m : std::as_const(list)) cb->addItem(m.name);

    int idx = cb->findText(prefer);
    if (idx < 0 && guessDraw) {
        static const QStringList kw = {
            QStringLiteral("image"), QStringLiteral("draw"), QStringLiteral("flux"),
            QStringLiteral("dall"), QStringLiteral("midjourney"), QStringLiteral("mj"),
            QStringLiteral("sd"), QStringLiteral("画"), QStringLiteral("绘图")
        };
        for (int i = 0; i < cb->count() && idx < 0; ++i) {
            const QString n = cb->itemText(i).toLower();
            for (const QString &k : kw)
                if (n.contains(k)) { idx = i; break; }
        }
    }
    if (idx < 0 && cb->count() > 0) idx = 0;
    if (idx >= 0) cb->setCurrentIndex(idx);
}

void AppWindow::setModels()
{
    if (!ai_ui) return;

    // 尽量保住当前选择；没有就用配置里存的；再没有才落到第一项
    const QString curChat = modelCombo ? modelCombo->currentText() : QString();
    const QString curDraw = drawModelCombo ? drawModelCombo->currentText() : QString();

    QString preferChat = curChat.isEmpty() ? g_config[QStringLiteral("aicode_model")].toString() : curChat;
    QString preferDraw = curDraw.isEmpty() ? g_config[QStringLiteral("draw_model")].toString() : curDraw;

    fillModelCombo(modelCombo,     ai_ui->modelList, preferChat, false);
    fillModelCombo(drawModelCombo, ai_ui->modelList, preferDraw, true);

    // 审核模型：第 0 项固定「同对话」（空 data），其余是模型名
    if (reviewModelCombo) {
        const QString preferReview = g_config.value(QStringLiteral("ai_review_model")).toString().trimmed();
        QSignalBlocker block(reviewModelCombo);
        reviewModelCombo->clear();
        reviewModelCombo->addItem(QStringLiteral("同对话"), QString());
        for (const auto &m : std::as_const(ai_ui->modelList))
            reviewModelCombo->addItem(m.name, m.name);
        int idx = 0;              // 配置为空 / 那个模型被删了 → 回退到「同对话」
        for (int i = 1; i < reviewModelCombo->count() && !preferReview.isEmpty(); ++i) {
            if (reviewModelCombo->itemData(i).toString() == preferReview) { idx = i; break; }
        }
        reviewModelCombo->setCurrentIndex(idx);
    }
}

// 「＋ 新对话」：同一个插件目录再开一条会话。
// 和「清空」的区别：清空会把左边那条记录一起删掉；这里只把当前上下文清干净，
// 旧的会话文件留在 data/ai_sessions 里，随时能点回去。
void AppWindow::newChat()
{
    if (m_stream) {
        QMessageBox::information(this, QStringLiteral("稍等"),
                                 QStringLiteral("当前还有请求在跑，先点「中断」再开新对话。"));
        return;
    }
    if (m_dir.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("还没选目录"),
                                 QStringLiteral("先点「打开文件夹」选一个插件目录，或「＋ 新建插件」建一个。"));
        return;
    }

    // 1. 当前上下文清空（插件目录里的 ui.py 这些东西一个都不动）
    sxw.remove(QStringLiteral("messages"));
    sxw.remove(QStringLiteral("usage"));
    m_qqPendingFiles.clear();                   // 新对话：上一条攒着待带的 QQ 文件也清掉
    sxw.remove(QStringLiteral("qq_pending_files"));
    W_file(m_dir + QStringLiteral("/ai对话.json"),
           QJsonDocument(sxw).toJson(QJsonDocument::Indented));

    // 2. 换个会话 id：下次保存会另开一个文件，不会把上一条覆盖掉。
    //    这里记的是「新对话」标记（不是删键）：重启后打开这个目录要给空白，
    //    不能自动把刚才那条旧会话又捡回来（否则用户会以为「新对话没生效」）。
    m_sessionId.clear();
    m_sessionTitle.clear();
    rememberSessionId(m_dir, QLatin1String(kSessionNewChatTag));

    // 3. 界面清空 + 用量归零（新会话从 0 起算）
    clearStream();
    m_prompt_tokens = 0;
    m_completion_tokens = 0;
    m_prompt_tokens_details = 0;
    m_lastUsageRaw.clear();
    m_lastPromptTokens = 0;
    m_lastCompletionTokens = 0;
    m_lastSentMsgCount = 0;
    m_lastChatMs = 0;
    updateTokenStatus();
    // 只是取消选中（这条新会话还没落盘，列表里没有它）。
    // 不重建树：重建会把用户折叠好的目录组又摊开，看着像「点一下列表就动一下」。
    if (m_histList) {
        m_histList->clearSelection();
        m_histList->setCurrentItem(nullptr);
    }

    addTextEvent(MessageType::AI, QStringLiteral(
        "新对话开好了，还是这个目录：%1\n"
        "左边旧的记录都没删，想回去点一下就行；AI笔记.md 也没动 —— 要接上次的进度，让它 read_file 读笔记。")
        .arg(QDir::toNativeSeparators(aiDirToStore(m_dir))));
    if (messageInput) messageInput->setFocus();
}

// ═══════════════════════════════════════════════════════════════════════════
//  QQ 转发：把这个工作台搬到手机 QQ 私聊里用
//
//  收：私聊 + appid 对 + id 对 + 对话模式开着 → **整条消息**交给工作台
//      （钩子在 core/global.cpp 的 Messages()，内置指令/插件一个都不走）
//  发：只有「这一串请求是 QQ 发起」时才发回 QQ（m_qqFromQq）；UI 里发的回复不上 QQ
//  内容：思考截断 1k / 工具只报「调了什么」（写改带行数）/ 工具返回不发 / 画图成功发图 / 正文分段
// ═══════════════════════════════════════════════════════════════════════════

// ── 审核转 QQ 的门：把「要你拍板」的内容发到手机，等人回「同意 / 拒绝」──
//   · 同时只允许一个在等（再来的直接拒掉，免得一条答复被两处抢走）
//   · GUI 线程等 = 局部 QEventLoop（200ms 轮询锁里的 done）。**绝不能干等** ——
//     界面要刷新、NetManager 要收发，主线程一堵，消息根本发不出去，用户永远收不到
//   · 工具线程等 = QWaitCondition（exec_cmd / run_python 跑在 m_execThread，那是个没有事件循环的裸线程）
//   · 答复由 qqOnIncoming 在**切 GUI 线程之前**写进来（GUI 正在等，切过去就是死锁）
namespace {

struct QqAskGate {
    QMutex          mtx;
    QWaitCondition  cond;
    bool            active   = false;      // 有请求在等
    bool            done     = false;      // 已经有答复
    bool            accepted = false;
    // 正在等的那条原文（`#ai审核` 重发卡片用；只在锁内读写）
    QString         title;
    QString         body;
};
QqAskGate g_qqAsk;

// 有没有请求在等（qqOnIncoming 在 bot 线程里问，纯锁）
bool qqAskPending()
{
    QMutexLocker l(&g_qqAsk.mtx);
    return g_qqAsk.active && !g_qqAsk.done;
}

// 记答复（bot 线程调；只动锁里的标量，不碰任何界面）
void qqAskReply(bool ok)
{
    QMutexLocker l(&g_qqAsk.mtx);
    if (!g_qqAsk.active || g_qqAsk.done) return;
    g_qqAsk.done     = true;
    g_qqAsk.accepted = ok;
    g_qqAsk.cond.wakeAll();
}

// 等答复；超时（人没回）= 拒绝。timedOut 用来区分「他自己点了拒绝」和「压根没回」
bool qqAskWait(int timeoutMs, bool *timedOut = nullptr)
{
    if (timedOut) *timedOut = false;

    if (QThread::currentThread() == qApp->thread()) {
        QEventLoop loop;
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, &loop, [&loop]() {
            QMutexLocker l(&g_qqAsk.mtx);
            if (g_qqAsk.done) loop.quit();
        });
        poll.start(200);
        QTimer::singleShot(timeoutMs, &loop, [&loop]() { loop.quit(); });
        loop.exec();
    } else {
        QElapsedTimer t;
        t.start();
        {
            QMutexLocker l(&g_qqAsk.mtx);
            while (!g_qqAsk.done && t.elapsed() < timeoutMs)
                g_qqAsk.cond.wait(&g_qqAsk.mtx, 200);
        }
    }

    QMutexLocker l(&g_qqAsk.mtx);
    const bool ok = g_qqAsk.done && g_qqAsk.accepted;
    if (timedOut) *timedOut = !g_qqAsk.done;
    g_qqAsk.active = false;
    g_qqAsk.done   = false;
    return ok;
}

// 审核卡片：正文（命令包在代码块里）+ 底部 QQ 按钮组。
// 按钮组写成 `#b:#{...}#b:#`，QQ 端会把 action.data 里的「同意 / 拒绝」画成两个按钮，
// 点一下就把 data 当一条消息发回来 —— 正好走 qqAskIsYes / qqAskIsNo，不用手打。
// ⚠ 这段一旦被 qqSendText 的 1600 字分段拆开，按钮就废了 → 调用方必须 split=false。
static QString qqAskCardText(const QString &title, const QString &body, int minutes)
{
    QString cmd = body;
    if (cmd.size() > 800)          // 800 字符 ≈ 2.4KB（中文），给按钮组和固定文案留够余量
        cmd = cmd.left(800)
              + QStringLiteral("\n…（后面还有 %1 字，完整内容在电脑上的工作台里）")
                    .arg(body.size() - 800);

    // 内容里本来就有 ``` 时改用 ~~~ 围栏，别让代码块提前闭合（审核要看的就是原文，不能删改）
    const QString fence = cmd.contains(QStringLiteral("```")) ? QStringLiteral("~~~")
                                                              : QStringLiteral("```");
    const QString block = fence + QStringLiteral("code\n") + cmd + QLatin1Char('\n') + fence;

    static const QString kKeyboard = QStringLiteral(
        "#b:#{\"keyboard\":{\"content\":{\"rows\":[{\"buttons\":["
        "{\"action\":{\"data\":\"同意\",\"enter\":true,\"permission\":{\"type\":2},\"type\":2,"
        "\"unsupport_tips\":\"QQ版本不支持\"},\"id\":\"1\","
        "\"render_data\":{\"label\":\"同意\",\"style\":1,\"visited_label\":\"同意\"}},"
        "{\"action\":{\"data\":\"拒绝\",\"permission\":{\"type\":2},\"type\":2,"
        "\"unsupport_tips\":\"QQ版本不支持\"},\"id\":\"2\","
        "\"render_data\":{\"label\":\"拒绝\",\"style\":1,\"visited_label\":\"拒绝\"}}]}]}}}#b:#");

    // 全用 + 拼接（不用 arg）：命令里可能有 %1 %2 这种，被后面的 arg 误替换就把内容改坏了
    return QStringLiteral("🛑 ") + title
           + QStringLiteral("\nAI 想执行下面的内容：\n\n") + block
           + QStringLiteral("\n\n回「同意」执行，「拒绝」取消（")
           + QString::number(minutes)
           + QStringLiteral(" 分钟内有效，不回 = 取消）。\n") + kKeyboard;
}

// 「同意」「是」「ok」这类；和否定分开判 —— 「不同意」里也含「同意」，必须先看否定。
bool qqAskIsNo(const QString &t)
{
    const QString s = t.trimmed().toLower();
    if (s.isEmpty()) return false;
    static const QStringList words = {
        QStringLiteral("拒绝"), QStringLiteral("不同意"), QStringLiteral("不确认"),
        QStringLiteral("不执行"), QStringLiteral("不批准"), QStringLiteral("不行"),
        QStringLiteral("不可以"), QStringLiteral("不要"), QStringLiteral("算了"),
        QStringLiteral("取消"), QStringLiteral("否"), QStringLiteral("停"),
        QStringLiteral("no"), QStringLiteral("stop"), QStringLiteral("cancel"), QStringLiteral("n")
    };
    for (const QString &w : words)
        if (s.contains(w)) return true;
    return false;
}

bool qqAskIsYes(const QString &t)
{
    QString s = t.trimmed().toLower();
    while (!s.isEmpty() && QStringLiteral("。！!.~～，, ").contains(s.at(s.size() - 1)))
        s.chop(1);
    static const QStringList words = {
        QStringLiteral("同意"), QStringLiteral("确认"), QStringLiteral("执行"), QStringLiteral("批准"),
        QStringLiteral("可以"), QStringLiteral("好"), QStringLiteral("是"), QStringLiteral("行"),
        QStringLiteral("ok"), QStringLiteral("yes"), QStringLiteral("y")
    };
    for (const QString &w : words)
        if (s == w) return true;
    return false;
}

// 下载下来的图按内容/url 命名，扩展名靠魔数猜（QQ 的 url 常常没有后缀）
QString qqImgExt(const QByteArray &b)
{
    if (b.startsWith(QByteArray::fromHex("89504e47"))) return QStringLiteral(".png");
    if (b.startsWith(QByteArray::fromHex("ffd8ff")))   return QStringLiteral(".jpg");
    if (b.startsWith(QByteArray("GIF8")))              return QStringLiteral(".gif");
    if (b.startsWith(QByteArray("RIFF")) && b.mid(8, 4) == QByteArray("WEBP"))
        return QStringLiteral(".webp");
    if (b.startsWith(QByteArray("BM")))                return QStringLiteral(".bmp");
    return QStringLiteral(".png");
}

// QQ 发来的图：[image,name=xx,url=https://...]（官方机器人就是这个标签）
// → 下到 tmp/ai_qq/，换成 ![](本地绝对路径)，后面的 climg 会把它压成 image_url 塞进上下文。
// 下不下来的把标签删掉（留着那一串 url 只会让模型当成正文乱猜）。
QString qqLocalizeImages(const QString &text, QStringList *notes)
{
    if (!text.contains(QStringLiteral("[image"))) return text;
    static const QRegularExpression reImg(QStringLiteral(R"(\[image([^\]]*)\])"));
    static const QRegularExpression reSrc(QStringLiteral(R"((?:url|path)=([^,\]\|]+))"));

    const QString dir = QDir(QCoreApplication::applicationDirPath())
                            .filePath(QStringLiteral("tmp/ai_qq"));
    QDir().mkpath(dir);

    QString out = text;
    QVector<QPair<QString, QString>> subs;
    QRegularExpressionMatchIterator it = reImg.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QRegularExpressionMatch um = reSrc.match(m.captured(1));
        if (!um.hasMatch()) continue;

        const QString src = um.captured(1).trimmed();
        QString local;
        if (src.startsWith(QLatin1String("http"), Qt::CaseInsensitive)) {
            QString err;
            const QByteArray bytes = fetchImageBytes(src, &err, 60000);
            if (!bytes.isEmpty() && looksLikeImageBytes(bytes)) {
                const QString name = QString::fromLatin1(
                    QCryptographicHash::hash(src.toUtf8(), QCryptographicHash::Sha1)
                        .toHex().left(16)) + qqImgExt(bytes);
                const QString p = QDir(dir).filePath(name);
                QFile f(p);
                if (f.open(QIODevice::WriteOnly)) {
                    f.write(bytes);
                    f.close();
                    local = QFileInfo(p).absoluteFilePath();
                }
            } else if (notes) {
                *notes << QStringLiteral("⚠ 有张图没下下来") + (err.isEmpty() ? QString()
                                                                          : QStringLiteral("：") + err);
            }
        } else if (QFileInfo::exists(src)) {
            local = QFileInfo(src).absoluteFilePath();
        }

        subs.append({m.captured(0),
                     local.isEmpty() ? QString()
                                     : QStringLiteral("![QQ图片](%1)").arg(local)});
    }
    for (const auto &kv : subs) out.replace(kv.first, kv.second);
    return out;
}

// QQ 发来的文件：[file,name=xx,type=...,size=...,url=https://...]
// → 下到 tmp/ai_qq/files/<文件名>，路径放进 *paths（单发文件时不触发 AI，攒到最后一次提问带上）。
// 无论下没下成，文件标签都从正文里剥掉。
static QString qqLocalizeFiles(const QString &text, QStringList *paths, QStringList *notes)
{
    if (!text.contains(QStringLiteral("[file"))) return text;
    static const QRegularExpression reFile(QStringLiteral(R"(\[file([^\]]*)\])"));
    static const QRegularExpression reName(QStringLiteral(R"(name=([^,\]]*))"));
    static const QRegularExpression reUrl(QStringLiteral(R"(url=([^\]]*))"));

    const QString dir = QDir(QCoreApplication::applicationDirPath())
                            .filePath(QStringLiteral("tmp/ai_qq/files"));
    QDir().mkpath(dir);

    auto safeName = [](QString n) {
        n = n.trimmed();
        n.replace(QLatin1String("%5D"), QStringLiteral("]"));
        n = QFileInfo(n).fileName();                    // 去掉任何目录成分，防 ../ 写出目录
        QString out;
        const QString bad = QStringLiteral("\\/:*?\"<>|");
        for (const QChar &ch : n) {
            if (ch.unicode() < 32 || bad.contains(ch)) out += QLatin1Char('_');
            else out += ch;
        }
        out = out.trimmed();
        if (out.isEmpty() || out == QLatin1String(".") || out == QLatin1String(".."))
            out = QStringLiteral("file");
        return out;
    };

    QString out = text;
    QVector<QPair<QString, QString>> subs;
    QRegularExpressionMatchIterator it = reFile.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString inner = m.captured(1);
        const QString rawName = reName.match(inner).captured(1).trimmed();
        const QString src     = reUrl.match(inner).captured(1).trimmed();
        const QString name    = safeName(rawName);

        QByteArray bytes;
        QString err;
        if (src.startsWith(QLatin1String("http"), Qt::CaseInsensitive)) {
            bytes = fetchImageBytes(src, &err, 300000);
        } else if (!src.isEmpty() && QFileInfo::exists(src)) {
            QFile f(src);
            if (f.open(QIODevice::ReadOnly)) bytes = f.readAll();
            else err = f.errorString();
        } else if (src.isEmpty()) {
            err = QStringLiteral("链接为空");
        } else {
            err = QStringLiteral("本地路径不存在");
        }

        QString local;
        if (!bytes.isEmpty()) {
            // 同名文件：内容完全一样就复用；不一样就在后面加 _2、_3，别把之前的覆盖了
            const QFileInfo nfi(name);
            const QString stem = nfi.completeBaseName();
            const QString suf  = nfi.suffix().isEmpty() ? QString()
                                                        : QLatin1Char('.') + nfi.suffix();
            QString target = QDir(dir).filePath(name);
            int seq = 2;
            while (QFile::exists(target)) {
                QFile ef(target);
                if (ef.size() == bytes.size() && ef.open(QIODevice::ReadOnly)
                    && ef.readAll() == bytes) {
                    local = QFileInfo(target).absoluteFilePath();
                    break;
                }
                target = QDir(dir).filePath(stem + QLatin1Char('_')
                                            + QString::number(seq++) + suf);
            }
            if (local.isEmpty()) {
                QFile f(target);
                if (f.open(QIODevice::WriteOnly)) {
                    const qint64 wrote = f.write(bytes);
                    f.flush();
                    f.close();
                    if (wrote == bytes.size())
                        local = QFileInfo(target).absoluteFilePath();
                    else
                        err = QStringLiteral("只写入 %1/%2 字节").arg(wrote).arg(bytes.size());
                } else {
                    err = f.errorString();
                }
            }
        }

        if (local.isEmpty()) {
            if (notes) *notes << QStringLiteral("⚠ 文件「%1」没下下来%2")
                                     .arg(name, err.isEmpty() ? QString()
                                                              : QStringLiteral("：") + err);
        } else if (paths) {
            paths->append(local);
        }
        subs.append({m.captured(0), QString()});
    }
    for (const auto &kv : subs) out.replace(kv.first, kv.second);
    return out;
}

// ── QQ 里「对话列表 / 切换对话」共用：扫一遍会话文件 ──
// onlyDir 非空 = 只看这个插件目录的会话；limit<=0 表示不限。
struct QqSessRow { QString file; QString title; QString dir; QDateTime t; int count = 0; };

static QVector<QqSessRow> qqSessionRows(const QString &sessionsPath, const QString &onlyDir,
                                       int limit = 0)
{
    QVector<QqSessRow> out;
    QDir dir(sessionsPath);
    if (!dir.exists()) return out;

    const QString key = normPlugDir(onlyDir);
    const QFileInfoList files = dir.entryInfoList(QStringList() << QStringLiteral("*.json"),
                                                  QDir::Files, QDir::Time);
    for (const QFileInfo &fi : files) {
        if (fi.fileName().startsWith(QLatin1Char('_'))) continue;    // _state.json 不是会话
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly)) continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();

        const QString d = o.value(QStringLiteral("dir")).toString();
        if (!key.isEmpty() && normPlugDir(d) != key) continue;

        QqSessRow r;
        r.file  = fi.absoluteFilePath();
        r.title = o.value(QStringLiteral("title")).toString().trimmed();
        if (r.title.isEmpty() || r.title == QStringLiteral("未命名会话")
            || r.title.startsWith(QStringLiteral("[上下文压缩]"))) {
            // 老文件/in-flight 保存的「未命名会话」，或标题被压缩说明抢了的：
            // 现从第一条真正的用户消息推一个标题出来
            const QString dt = deriveSessionTitle(o.value(QStringLiteral("messages")).toArray());
            if (!dt.isEmpty()) r.title = dt;
        }
        if (r.title.isEmpty()) r.title = QStringLiteral("(未命名会话)");
        r.dir   = d;
        r.t     = fi.lastModified();
        r.count = o.value(QStringLiteral("messages")).toArray().size();
        out.append(r);
        if (limit > 0 && out.size() >= limit) break;
    }
    return out;
}

// 命令清单：方括号里写指令、括号留空 —— QQ 端会把 [x]() 画成能点的命令样式，
// 比一坨「发xx可以如何如何」的散文好认。指令统一带 #，不带 # 的文字一律当对话内容。
static QString qqCmdHelp()
{
    // 一行一个：手机上并排两三个命令看不清，还容易被误读成一条
    return QStringLiteral(
        "指令都以 # 开头（不带 # 的一律当对话内容交给 AI）：\n"
        "[#中断]()  停掉正在跑的这轮\n"
        "[#ai审核]()  重发待确认的命令\n"
        "[#审核 自动]()  审核方式：自动 / 不审核 / 每次\n"
        "[#屏蔽思考]()  不在 QQ 发深度思考（[#显示思考]() 恢复）\n"
        "[#屏蔽工具]()  不在 QQ 发工具调用提示（[#显示工具]() 恢复）\n"
        "[#转发设置]()  看当前屏蔽了什么\n"
        "[#新对话]()\n"
        "[#对话列表]()  列历史对话\n"
        "[#切换对话 2]()  按序号或标题里的字\n"
        "[#文件夹列表]()  列插件目录\n"
        "[#指定文件夹 2]()  按序号或名字\n"
        "[#新建插件 名字]()\n"
        "[#设置会话群]()  在群里 @我 发：接这个群（换个群再发一次就切过去）\n"
        "[#退出对话模式]()");
}

// 命令审核三档的显示名（右栏勾选框 / #审核 / #ai审核 共用一套说法）
static QString qqModeName(const QString &m)
{
    if (m == QStringLiteral("off"))  return QStringLiteral("不审核（直接执行）");
    if (m == QStringLiteral("auto")) return QStringLiteral("自动审核（只放行不危险的）");
    return QStringLiteral("每次都问");
}

// 标题放进 [x]() 之前先洗一遍：里面再来个 ] 或 ) 会把整行 markdown 截断
static QString qqMdSafe(QString s)
{
    s.replace(QLatin1Char('['), QChar(0xFF3B));     // ［
    s.replace(QLatin1Char(']'), QChar(0xFF3D));     // ］
    s.replace(QLatin1Char('('), QChar(0xFF08));     // （
    s.replace(QLatin1Char(')'), QChar(0xFF09));     // ）
    s.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return s.trimmed();
}

// 可切换的插件文件夹：查找范围和 switchDirTo 完全一致
// （exe/plugins、exe/plugin，以及当前目录的上一级 —— 用户在别处建的插件也能列出来）。
// 返回绝对路径，去重后按名字排序；序号直接用这个顺序。
static QStringList qqPluginDirPaths(const QString &curDir)
{
    QStringList roots;
    roots << QCoreApplication::applicationDirPath() + QStringLiteral("/plugins")
          << QCoreApplication::applicationDirPath() + QStringLiteral("/plugin");
    if (!curDir.isEmpty())
        roots << QFileInfo(QDir(curDir).absolutePath()).absolutePath();

    QStringList out;
    for (const QString &r : roots) {
        QDir d(r);
        if (!d.exists()) continue;
        const QFileInfoList ls = d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QFileInfo &fi : ls) {
            const QString p = QDir::cleanPath(fi.absoluteFilePath());
            if (!out.contains(p, Qt::CaseSensitive)) out << p;
        }
    }
    std::sort(out.begin(), out.end(), [](const QString &a, const QString &b) {
        return QFileInfo(a).fileName().compare(QFileInfo(b).fileName(), Qt::CaseInsensitive) < 0;
    });
    return out;
}

} // namespace

// 按配置把自己挂到 g_aiQqRouter 上（开 → 接管；关 → 交还）
void AppWindow::qqBindRouter()
{
    const bool on = g_config.value(QStringLiteral("ai_qq_forward")).toBool(false);
    const int  appid = g_config.value(QStringLiteral("ai_qq_appid")).toInt(0);
    const QString oid = g_config.value(QStringLiteral("ai_qq_openid")).toString().trimmed();

    if (on && appid > 0 && !oid.isEmpty()) {
        g_qqOwner = this;                    // 后开的顶掉先开的（同一时刻只一个人接管）
        m_qqAppid  = appid;
        m_qqOpenid = oid;
        // 群会话（在群里 @我 发过 [#设置会话群] 才有）：只记群号，人还是上面那个 openid
        m_qqGroupId   = g_config.value(QStringLiteral("ai_qq_group_id")).toString().trimmed();
        m_qqSendType    = 2;
        m_qqSendId.clear();
        m_qqLastMsgId.clear();
        m_qqLastMsgMs   = 0;
        m_qqPassiveLeft = 0;
        // 告诉框架「谁的私聊被接管了」：botnomsg 据此不再给**这个人**补「找不到指令」。
        // 只写 appid + 你的 openid —— 别人的私聊该兜底还是兜底。
        // **只在对话模式已开时**才登记 —— 光开着开关、还没进对话模式时，
        // 私聊发「你好」照旧该由机器人自己回兜底，不能被我们悄悄吞掉。
        qqSyncOwn();
        g_aiQqRouter = [](int a, int t, const QString &u, const QString &sid,
                          const QString &tx, const QString &mid) -> bool {
            AppWindow *w = g_qqOwner.data();
            if (!w) return false;
            return w->qqOnIncoming(a, t, u, sid, tx, mid);
        };
        // 审核（要执行命令前那个确认框）也转到 QQ：钩子里再判断是不是 QQ 发起的任务
        g_aiAskUser = [](const QString &title, const QString &body, bool *ok) -> bool {
            AppWindow *w = g_qqOwner.data();
            if (!w) return false;
            return w->qqAskForCommand(title, body, ok);
        };
    } else {
        if (g_qqOwner == this) {
            g_qqOwner = nullptr;
            aiQqOwnSet(0, QStringList(), false);
        }
        if (g_qqOwner.isNull()) {
            g_aiQqRouter = nullptr;
            g_aiAskUser  = nullptr;
            aiQqOwnSet(0, QStringList(), false);
        }
        m_qqAppid = 0;
        m_qqOpenid.clear();
        // 群号只清内存，g_config 里保留（下次打开开关还在）
        m_qqGroupId.clear();
        m_qqSendId.clear();
        m_qqSendType    = 2;
        m_qqLastMsgId.clear();
        m_qqLastMsgMs   = 0;
        m_qqPassiveLeft = 0;
    }
    qqUpdateState();
}

// 登记「工作台正在接管哪个号、哪个人」。两条都要满足：
//   · 转发开关开着、appid/openid 填全（否则谈不上接管）
//   · 已经进了对话模式（只是开开关的话，机器人自己的兜底该照常工作）
void AppWindow::qqSyncOwn()
{
    const bool on = qqChk && qqChk->isChecked()
                    && m_qqAppid > 0 && !m_qqOpenid.isEmpty()
                    && g_config.value(QStringLiteral("ai_qq_mode")).toBool(false);
    // ids 两种写法都放进去：events 里这条私聊可能以 union_openid 或 author.id 出现，
    // 用户从 WebUI 抄的也可能只有一个（qqOnIncoming 的认人逻辑同样两种都认）。
    // 群会话把**群号**也放进来：botnomsg 收群消息时传的第 3 参就是 group_openid，
    // 对上就说明「这个群的未命中兜底该让路」（否则群里 @我 说句闲话会冒出模板那句）。
    QStringList ids{m_qqOpenid, m_qqSendId};
    if (!m_qqGroupId.isEmpty()) ids << m_qqGroupId;
    aiQqOwnSet(m_qqAppid, ids, on);
}

void AppWindow::qqUpdateState()
{
    if (!qqStateLabel || !qqChk) return;

    const QString tip = QStringLiteral(
        "打开开关、填好机器人 appid 和你的 openid 后，在手机 QQ 私聊机器人发「切换对话模式」，\n"
        "之后你说的每句话都会交给这个工作台（不再当指令处理）。\n"
        "群里也想用：把机器人拉进群，@它 发 [#设置会话群]() 接这个群（换个群再发一次就切过去）。\n"
        "触发的人始终是上面填的那个 openid；回复哪来发哪去 —— 群消息回群，私聊回私聊。\n"
        "注意：私聊主动消息需要你在机器人资料卡里把「主动消息」打开，否则 QQ 侧会拒收。");
    qqStateLabel->setToolTip(tip);

    if (!qqChk->isChecked()) {
        qqStateLabel->setText(QStringLiteral("未开启"));
        return;
    }
    if (m_qqAppid <= 0 || m_qqOpenid.isEmpty()) {
        qqStateLabel->setText(QStringLiteral("待填 appid / openid"));
        return;
    }
    const bool mode = g_config.value(QStringLiteral("ai_qq_mode")).toBool(false);
    // 一行就这点宽度，说清状态就行；完整说明在 tooltip 里
    qqStateLabel->setText(mode ? (m_qqGroupId.isEmpty() ? QStringLiteral("✓ 对话模式已开")
                                                        : QStringLiteral("✓ 对话模式 · 群"))
                               : QStringLiteral("待机 · 发「切换对话模式」"));
}

// 这一轮回复该发到哪：群模式用群号（收到群消息时 m_qqSendId 本身就是群号，
// 重启后还没收到消息就退回配置里存的群号），私聊用最近一条私聊的 openid。
QString AppWindow::qqTargetId() const
{
    if (m_qqSendType == 0)
        return m_qqSendId.isEmpty() ? m_qqGroupId : m_qqSendId;
    return m_qqSendId;
}

// 发一条到 QQ（长了按行分段；split=false 用于图片标签那种不能切的）
void AppWindow::qqSendText(const QString &text, bool split)
{
    if (text.trimmed().isEmpty()) return;
    if (m_qqAppid <= 0) return;

    // 队列只归 GUI 线程管：别的线程调过来先投回去（不然队列会打架）
    if (QThread::currentThread() != qApp->thread()) {
        const QString s = text;
        QMetaObject::invokeMethod(this, [this, s, split]() { qqSendText(s, split); },
                                  Qt::QueuedConnection);
        return;
    }

    // 发送目标在**入队时**就定死（泵 300ms 后才取；中途切群/切私聊不能把旧消息带走）
    const int     snapType   = (m_qqSendType == 0) ? 0 : 2;
    const QString snapTarget = qqTargetId();
    auto push = [this, snapType, snapTarget](const QString &s) {
        m_qqOut.append(QqOutMsg{s, snapType, snapTarget});
    };

    // 先按长度拆好（QQ 单条有上限，超了整条被拒），再逐条入队
    if (!split || text.size() <= 1600) {
        push(text);
    } else {
        // 长正文按行凑；单行本身就超长（代码块那种）才硬切 —— 尽量找个换行，别把 markdown 切断
        const QStringList lines = text.split(QLatin1Char('\n'));
        QString buf;
        for (const QString &ln : lines) {
            if (!buf.isEmpty() && buf.size() + ln.size() + 1 > 1600) {
                push(buf);
                buf.clear();
            }
            QString rest = ln;
            while (rest.size() > 1600) {
                push(rest.left(1600));
                rest = rest.mid(1600);
            }
            buf += rest;
            buf += QLatin1Char('\n');
        }
        if (!buf.trimmed().isEmpty()) push(buf);
    }

    if (!m_qqOutTimer) {
        m_qqOutTimer = new QTimer(this);
        m_qqOutTimer->setSingleShot(true);
        connect(m_qqOutTimer, &QTimer::timeout, this, &AppWindow::qqPumpOut);
    }
    if (!m_qqOutTimer->isActive()) qqPumpOut();      // 空转（上一条早发完了）就立刻发
}

// 队列泵：发一条，然后隔 300ms 再发下一条。
// 顺序上「思考 → 正文 → 审核卡片」必须严格先后到，间隔也顺带避开主动消息的频率限制。
void AppWindow::qqPumpOut()
{
    if (m_qqOut.isEmpty()) return;
    const QqOutMsg item = m_qqOut.takeFirst();

    QQBotClient *c = m_botClients.value(m_qqAppid, nullptr);
    // 目标/类型都用入队时的快照 —— 中途切了群还是私聊，这条也回它原来那个会话
    const int sendType  = (item.type == 0) ? 0 : 2;        // 0=群 2=私聊
    const QString target = item.target;                    // 群=group_openid，私聊=user openid
    if (c && !target.isEmpty() && !item.text.trimmed().isEmpty()) {
        QString t = item.text;                 // send_msgAsync 第 4 参是非 const 引用（里面会改写正文）
        // msgid 留空 = 主动消息（不是被动回复，不需要用户刚发过话）。
        // ⚠ 群聊的主动消息每月每群只有 4 条额度，这么发两天就废了 →
        //    群里改成「带最近一条消息 msgid」的被动回复（5 分钟内有效，同一条最多回 5 次，
        //    m_qqPassiveLeft 数着用，用完才退回主动消息）。私聊照旧主动消息，那边开了权限。
        QString mid;
        if (sendType == 0 && m_qqPassiveLeft > 0 && !m_qqLastMsgId.isEmpty() && m_qqLastMsgMs > 0
            && QDateTime::currentMSecsSinceEpoch() - m_qqLastMsgMs < 4 * 60 * 1000) {
            mid = m_qqLastMsgId;
            --m_qqPassiveLeft;
        }
        // pname 用方括号开头 = 框架自己发的，不参与签到聚合那套改写
        c->send_msgAsync(sendType, target, QStringLiteral("[AI工作台]"), t, mid);
    }
    if (!m_qqOut.isEmpty() && m_qqOutTimer) m_qqOutTimer->start(300);
}

// 审核钩子：只有「这一串请求是 QQ 发起的」才接管；否则返回 false，照旧在电脑上弹窗。
// 等待方式见 qqAskWait：GUI 线程转事件循环、工具线程用条件变量，两边都能被
// qqOnIncoming 从 bot 线程写进来的答复唤醒。
bool AppWindow::qqAskForCommand(const QString &title, const QString &body, bool *ok)
{
    if (ok) *ok = false;
    if (!m_qqFromQq || qqTargetId().isEmpty() || m_qqAppid <= 0) return false;   // UI 发起的：正常弹窗
    if (!g_config.value(QStringLiteral("ai_qq_mode")).toBool(false)) return false;

    auto post = [this](const QString &s) {
        // split=false：审核卡片末尾挂着 #b:#{...}#b:# 按钮组，被分段拆开就废了
        if (QThread::currentThread() == qApp->thread())
            qqSendText(s, false);
        else
            QMetaObject::invokeMethod(this, [this, s]() { qqSendText(s, false); }, Qt::QueuedConnection);
    };

    {
        QMutexLocker l(&g_qqAsk.mtx);
        if (g_qqAsk.active) {
            // 已经有一条在等：这条按「拒绝」处理 —— 安全方向，也避免一条答复被两处抢走
            l.unlock();
            post(QStringLiteral("⚠ 同时有多个确认请求，这条先按「拒绝」处理了。"));
            return true;
        }
        g_qqAsk.active   = true;
        g_qqAsk.done     = false;
        g_qqAsk.accepted = false;
        g_qqAsk.title    = title;      // #ai审核 重发卡片用
        g_qqAsk.body     = body;
    }

    const int kMinutes = 10;
    post(qqAskCardText(title, body, kMinutes));

    // 电脑这边也留一条记录：不然界面上看不出它为什么停住了
    if (QThread::currentThread() == qApp->thread())
        addTextEvent(MessageType::AI, QStringLiteral("📱 已把要执行的内容发到 QQ，等对方确认…"));
    else
        QMetaObject::invokeMethod(this, [this]() {
            addTextEvent(MessageType::AI, QStringLiteral("📱 已把要执行的内容发到 QQ，等对方确认…"));
        }, Qt::QueuedConnection);

    bool timedOut = false;
    const bool accepted = qqAskWait(kMinutes * 60 * 1000, &timedOut);

    if (timedOut)
        post(QStringLiteral("⏰ 等了 %1 分钟没回，这条按「拒绝」处理了。").arg(kMinutes));

    if (ok) *ok = accepted;
    return true;
}

// 正文里 AI 可能会写 ![说明](assets/x.png)（工作台里能直接显示），
// 但 QQ 不认 markdown 图片 —— 把**本地存在**的换成框架的 [image,path=绝对路径]，
// http 链接原样留着（腾讯自己的 markdown 认链接图，认不出也只是不出图，不会发错）。
static QString qqInlineImages(const QString &md, const QString &dir)
{
    if (md.isEmpty()) return md;
    static const QRegularExpression re(QStringLiteral(R"(!\[[^\]]*\]\(([^)]+)\))"));
    QString out = md;
    QRegularExpressionMatchIterator it = re.globalMatch(md);
    QVector<QPair<QString, QString>> subs;      // 先收集再替换，避免边匹配边改串
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString raw = m.captured(1).trimmed();
        if (raw.startsWith(QLatin1String("http"), Qt::CaseInsensitive)) continue;
        QString p = QDir(dir).filePath(raw);
        p = QFileInfo(p).absoluteFilePath();
        if (!QFileInfo::exists(p)) continue;
        subs.append({m.captured(0), QStringLiteral("[image,path=%1]").arg(p)});
    }
    for (const auto &kv : subs) out.replace(kv.first, kv.second);
    return out;
}

// 一轮回复落地后，把「思考 / 工具 / 图 / 正文」发回 QQ。
// ⚠ 有工具调用时**不能**用这个：工具（画图、跑命令）可能几十秒，用户会先看到一片空白，
// 画完才收到「🧠 思考」和「我打算画个…」。所以那种情况拆成两次调用：
//   工具**前** qqFlushSay（思考 + 正文）→ 工具跑 → 工具**后** qqFlushTools（🔧 摘要 + 图）。
void AppWindow::qqFlushTurn(const QString &reason, const QString &content)
{
    qqFlushSay(reason, content);
    qqFlushTools();
}

// 思考 + 正文：工具执行前就发，别让人干等
void AppWindow::qqFlushSay(const QString &reason, const QString &content)
{
    if (!m_qqFromQq || qqTargetId().isEmpty()) return;   // UI 里发起的对话：一个字都不上 QQ

    // 1) 深度思考：包在代码块里（QQ 的 markdown 会按原文显示，不会被它自己解析坏；
    //    以前直接甩裸文本，带 * _ ` 的思考很容易被吃掉/整条发不出去）。
    //    上限 2048 字节：QQ 单条 1600 字左右会被拒，中文 682 字 ≈ 2048 字节，留足余量。
    //    短于 50 字的不发 —— 工具轮一轮一条「嗯，先看看文件」会刷屏，没信息量。
    //    #屏蔽思考 关掉后整段跳过（默认开，g_config 没这个键也当开）。
    const QString r = reason.trimmed();
    const bool showThink = g_config.value(QStringLiteral("ai_qq_show_think")).toBool(true);
    if (showThink && r.size() >= 50) {
        const int kMaxBytes = 2048;
        QString head;
        int used = 0;
        bool cut = false;
        for (const QChar &ch : r) {
            const int n = QString(ch).toUtf8().size();      // UTF-8 字节数（中文 3）
            if (used + n > kMaxBytes || head.size() >= 1500) { cut = true; break; }
            head += ch;
            used += n;
        }
        QString body = QStringLiteral("🧠 思考\n```\n") + head;
        if (cut)
            body += QStringLiteral("\n…（思考到这儿截断了，完整内容在电脑上的工作台里）");
        body += QStringLiteral("\n```");
        // split=false：代码块的三根反引号不能被按行拆到两条消息里，否则 QQ 上就是两截
        qqSendText(body, false);
    }

    // 正文（里面的本地图片换成能发到 QQ 的标签）
    if (!content.trimmed().isEmpty()) qqSendText(qqInlineImages(content, m_dir));
}

// 工具摘要 + 画好的图：工具**跑完之后**才发（摘要里的 diff / 图片这时才齐）
void AppWindow::qqFlushTools()
{
    const QStringList tools = m_qqTools;
    const QStringList code  = m_qqCode;
    const QStringList imgs  = m_qqImages;
    m_qqTools.clear();
    m_qqCode.clear();
    m_qqImages.clear();

    if (!m_qqFromQq || qqTargetId().isEmpty()) return;

    // #屏蔽工具：🔧 摘要和「跑了这段 python/命令」代码块都不发（画好的图照发）。
    // 默认开（g_config 没这个键也当开）。
    const bool showTools = g_config.value(QStringLiteral("ai_qq_show_tools")).toBool(true);

    // 工具：只报「调了什么」；写/改文件顺带带改了几行（+18 −15 那种）。
    // **工具返回的内容一律不发** —— 用户明确不要，几千字刷屏没意义。
    if (showTools && !tools.isEmpty()) {
        QStringList shown = tools.mid(0, 8);
        QString s = QStringLiteral("🔧 ") + shown.join(QStringLiteral("、"));
        if (tools.size() > shown.size()) s += QStringLiteral(" 等 %1 个").arg(tools.size());
        qqSendText(s);
    }

    // 执行类工具跑的内容（代码块）：QQ 上只看「试跑一段」等于不知道跑了啥
    if (showTools) {
        for (const QString &c : code)
            qqSendText(c, false);            // 代码块的三反引号不能被按行拆开
    }

    // 画成功的图：直接甩给 QQ（[image,path=本地绝对路径] 框架会自己上传）
    if (!imgs.isEmpty()) {
        QString s;
        for (const QString &p : imgs) s += QStringLiteral("[image,path=%1]").arg(p);
        qqSendText(s, false);                // 图标签不能按长度切
    }
}


// 收到 QQ 消息（钩子跑在 bot 线程池里，这里自己切回 GUI 线程）
bool AppWindow::qqOnIncoming(int appid, int type, const QString &user,
                             const QString &sendId, const QString &text,
                             const QString &msgid)
{
    if (type != 0 && type != 2) return false;          // 0=群 2=私聊；频道(1/3)等其它来源不接
    if (appid != m_qqAppid || m_qqAppid <= 0) return false;

    // 这条分支里还可能在 bot 线程上：发消息一律投回 GUI 线程
    auto postAny = [this](const QString &s) {
        QMetaObject::invokeMethod(this, [this, s]() { qqSendText(s); }, Qt::QueuedConnection);
    };

    // ── 先认人，再解析指令：**只有配置里那个 openid 能触发**（私聊、群都一样） ──
    // 群里和私聊的 ev.user 都是 author.union_openid（见 parseMessageEvent），同一个人是同一个值，
    // 所以不需要另存一套「群成员 openid」。私聊里 ev.groupId 是 author.id，也可能就是配置值。
    const bool sameUser = !m_qqOpenid.isEmpty()
                          && (user.compare(m_qqOpenid, Qt::CaseInsensitive) == 0
                              || sendId.compare(m_qqOpenid, Qt::CaseInsensitive) == 0);

    if (!sameUser) {
        // 唯一例外：群里想设置会话群、但配置里的 openid 和群里的 union_openid 对不上
        // （从 WebUI 抄的可能是私聊 author.id）→ 说清楚该填哪个，别让人以为功能坏了。
        // 只在**还没接过群**时提示，已经设过之后别人在别的群发这句就静默交回原逻辑。
        if (type == 0 && m_qqGroupId.isEmpty() && text=="#设置会话群") {
            postAny(QStringLiteral("设置没生效：你在群里是 …%1，和设置里填的 openid 对不上。\n"
                                   "把设置弹窗里的 openid 换成上面这个再发一次。")
                    .arg(user.right(8)));
            return true;
        }
        return false;
    }

    // 指令一律 # 开头：# 后面的才是指令体，其余任何文字（哪怕长得像指令）都当对话内容 ——
    // 「新对话」这种话在聊天里完全可能出现，不 # 化就会误吞。
    // text 在 qqbotclient 里已经 trim 过，这里不再 trimmed()；指令直接跟 "#xxx" 字面量比，
    // 全角 ＃ 和「# 后面多打的空格」先归一（cmd 与 text 隐式共享，普通消息不拷正文）。
    QString cmd = text;
    if (cmd.startsWith(QChar(0xFF03))) cmd[0] = QLatin1Char('#');
    if (cmd.size() > 1 && cmd.startsWith(QLatin1Char('#')) && cmd.at(1).isSpace())
        cmd = QLatin1Char('#') + cmd.mid(1).trimmed();
    const bool hashed = cmd.startsWith(QLatin1Char('#'));
    const bool modeNow = g_config.value(QStringLiteral("ai_qq_mode")).toBool(false);
    // 入口命令留个宽容：没进对话模式时直接发「切换对话模式」（不带 #）也认，
    // 那时它不可能是对话内容（没进模式，非 # 消息本来就被放行给内置指令）
    const bool isToggle = (cmd == QStringLiteral("#切换对话模式"))
                          || (!modeNow && cmd == QStringLiteral("切换对话模式"));
    const bool isExit   = (cmd == QStringLiteral("#退出对话模式") || cmd == QStringLiteral("#结束对话模式"));
    const bool wantGroup = (text=="#设置会话群");

    if (wantGroup) {
        if (type != 0) {
            // 提示要发回**这条**消息的来源：上一轮的 target 可能还挂在群里
            QMetaObject::invokeMethod(this, [this, type, sendId]() {
                m_qqSendType = (type == 0) ? 0 : 2;
                m_qqSendId   = sendId;
                qqSendText(QStringLiteral("这是群指令：到目标群里 @我 发 [#设置会话群]() 才有用。"));
            }, Qt::QueuedConnection);
            return true;
        }
        QMetaObject::invokeMethod(this, [this, sendId, msgid]() {
            m_qqGroupId     = sendId;
            m_qqSendId      = sendId;
            m_qqSendType    = 0;
            // 这条消息就是被动回复的额度来源，先挂上
            if (!msgid.isEmpty()) {
                m_qqLastMsgId   = msgid;
                m_qqLastMsgMs   = QDateTime::currentMSecsSinceEpoch();
                m_qqPassiveLeft = 4;            // 官方同一条最多回 5 次，留一次余量
            }
            g_config[QStringLiteral("ai_qq_group_id")] = m_qqGroupId;
            saveConfig();
            qqSyncOwn();
            qqUpdateState();
            qqSendText(QStringLiteral("✅ 已把这个群设成工作台会话群。\n"
                                      "之后**只有你**在群里 @我 说话才会转给工作台，其他人 @我 不触发。\n"
                                      "回复跟着消息走：群里的回这个群，私聊照旧回私聊。\n"
                                      "想换群：到另一个群里 @我 再发一次 [#设置会话群]()"));
        }, Qt::QueuedConnection);
        return true;
    }

    // 群消息：只接「设置过的那个群」，别的群 @我 一律交回原逻辑
    if (type == 0
        && (m_qqGroupId.isEmpty()
            || sendId.compare(m_qqGroupId, Qt::CaseInsensitive) != 0))
        return false;

    // 过了认人和群校验，才把「这一轮的发送目标」刷成这条消息的来源 —— 后面
    // #中断 / #ai审核 / 审核答复 都在别的线程或别的时机发消息，靠它才回得到
    // 「刚才发话的那个会话」（群 or 私聊）。投递顺序是 FIFO：它排在下面那些发消息任务前面。
    QMetaObject::invokeMethod(this, [this, type, sendId, msgid]() {
        m_qqSendType = (type == 0) ? 0 : 2;
        m_qqSendId   = sendId;
        if (!msgid.isEmpty()) {
            m_qqLastMsgId   = msgid;
            m_qqLastMsgMs   = QDateTime::currentMSecsSinceEpoch();
            m_qqPassiveLeft = 4;
        }
    }, Qt::QueuedConnection);

    // ── 中断：# 开头所以不会被当成对话内容发下去 ──
    // 审核等待中也认（顺带当成「拒绝」，不然命令线程还要白等 10 分钟）
    if (cmd == QStringLiteral("#中断") || cmd == QStringLiteral("#停止")
        || cmd == QStringLiteral("#停止任务")) {
        if (qqAskPending()) qqAskReply(false);
        QMetaObject::invokeMethod(this, [this]() {
            if (m_stream) {
                m_stream->userAborted = true;
                if (m_stream->reply) m_stream->reply->abort();
                // ⚠ 同样别手动 reset：abort 只是排 finished 事件，先 reset 会让
                //    onStreamFinished 直接 return —— 收尾那条「⏹ 已中断，本轮结束」就没了。
            } else if (m_drawing) {
                m_drawCancel = true;
                qqSendText(QStringLiteral("⏹ 已取消画图。"));
            } else if (m_run) {
                qxzd = true;
                qqSendText(QStringLiteral("⏹ 已中断命令执行。"));
            } else {
                qqSendText(QStringLiteral("现在没在跑，不用中断。"));
            }
            updateSendBtn();
            addTextEvent(MessageType::AI, QStringLiteral("📱 QQ 发来「中断」"));
        }, Qt::QueuedConnection);
        return true;
    }

    // ── #ai审核：把正在等的那张卡片再发一遍（通知滑走了 / 消息被删了时用）──
    // 必须放在「审核等待中」判定**之前**：否则它会被人当成一条既非同意也非拒绝的答复，
    // 只会得到「正在等你确认上一句」那句，卡片永远调不出来。
    if (cmd == QStringLiteral("#ai审核") || cmd == QStringLiteral("#AI审核")
        || cmd == QStringLiteral("#待审核") || cmd == QStringLiteral("#查看审核")) {
        QString ttl, bdy;
        bool waiting = false;
        {
            QMutexLocker l(&g_qqAsk.mtx);
            waiting = g_qqAsk.active && !g_qqAsk.done;
            if (waiting) { ttl = g_qqAsk.title; bdy = g_qqAsk.body; }
        }
        if (waiting) {
            QMetaObject::invokeMethod(this, [this, ttl, bdy]() {
                qqSendText(qqAskCardText(ttl, bdy, 10), false);
            }, Qt::QueuedConnection);
        } else {
            const QString mode = g_config.value(QStringLiteral("ai_confirm_mode")).toString();
            postAny(QStringLiteral("现在没有等你确认的内容。\n"
                                   "命令审核方式：") + qqModeName(mode)
                    + QStringLiteral("\n改方式发 [#审核 自动]() / [#审核 不审核]() / [#审核 每次]()"));
        }
        return true;
    }

    // ── #审核：在手机上直接改命令审核方式（和右栏那个下拉框同一份配置）──
    // 不带参数 = 看当前是哪种；认「自动 / 不审核 / 每次」这几种说法（也吃 off/auto/ask）。
    // 也放在「审核等待中」之前：#审核 不是答复，不该被那句「正在等你确认」吞掉。
    QString askCmd = hashed ? cmd.mid(1) : QString();   // # 后面的指令体
    if (askCmd == QStringLiteral("不审核"))          askCmd = QStringLiteral("审核 不审核");
    else if (askCmd == QStringLiteral("自动审核"))   askCmd = QStringLiteral("审核 自动");
    if (askCmd == QStringLiteral("审核") || askCmd.startsWith(QStringLiteral("审核 "))
        || askCmd.startsWith(QStringLiteral("审核　")) || askCmd.startsWith(QStringLiteral("审核:"))) {
        QString arg = askCmd.mid(2).trimmed();
        arg.remove(QStringLiteral("方式"));
        arg.remove(QStringLiteral("命令"));
        arg = arg.trimmed();
        QString want;                       // 空 = 只是查看
        bool bad = false;
        if (arg.isEmpty() || arg == QStringLiteral("查看") || arg == QStringLiteral("?")) {
            want.clear();
        } else if (arg.contains(QStringLiteral("不审")) || arg == QStringLiteral("off")
                   || arg == QStringLiteral("关闭") || arg.contains(QStringLiteral("放行"))) {
            want = QStringLiteral("off");
        } else if (arg.contains(QStringLiteral("自动")) || arg == QStringLiteral("auto")) {
            want = QStringLiteral("auto");
        } else if (arg.contains(QStringLiteral("每次")) || arg.contains(QStringLiteral("询问"))
                   || arg == QStringLiteral("ask")) {
            want = QStringLiteral("ask");
        } else {
            bad = true;
        }
        // 配置和界面都只能在 GUI 线程动
        QMetaObject::invokeMethod(this, [this, want, bad]() {
            QString head;
            if (!want.isEmpty()) {
                g_config[QStringLiteral("ai_confirm_mode")] = want;
                g_不审核   = (want == QStringLiteral("off"));
                g_自动审核 = (want == QStringLiteral("auto"));
                if (confirmModeCombo) {
                    const QSignalBlocker b(confirmModeCombo);
                    const int ci = confirmModeCombo->findData(want);
                    if (ci >= 0) confirmModeCombo->setCurrentIndex(ci);
                }
                saveConfig();
                head = QStringLiteral("✅ 命令审核方式已改成：") + qqModeName(want);
                if (want == QStringLiteral("off"))
                    head += QStringLiteral("\n⚠ 之后 AI 跑命令不再问你，出错只能靠代码备份回滚。");
            } else if (bad) {
                head = QStringLiteral("用法：[#审核 自动]() / [#审核 不审核]() / [#审核 每次]()");
            }
            const QString cur = g_config.value(QStringLiteral("ai_confirm_mode")).toString();
            qqSendText((head.isEmpty() ? QString() : head + QStringLiteral("\n\n"))
                       + QStringLiteral("当前：") + qqModeName(cur));
        }, Qt::QueuedConnection);
        return true;
    }

    // ── 审核等待中：这条消息就是答复 ──
    // **必须在这个位置判**（还没切 GUI 线程）：GUI 线程正卡在等答复里，
    // 这时候再 invokeMethod 过去就谁也等不到谁。答复只动锁里的标量，纯数据，线程安全。
    if (qqAskPending()) {
        const QString ans = hashed ? cmd.mid(1) : cmd;          // #同意 / 同意 都认
        if (qqAskIsNo(ans)) {
            qqAskReply(false);
            postAny(QStringLiteral("❌ 已拒绝，这条不执行。"));
        } else if (qqAskIsYes(ans)) {
            qqAskReply(true);
            postAny(QStringLiteral("✅ 已同意，继续跑。"));
        } else {
            postAny(QStringLiteral("⏳ 正在等你确认上一条：回「同意」执行，「拒绝」取消（或发 #中断）。"));
        }
        return true;
    }


    // 指令（# 开头，或那个宽容的入口）任何时候都收；普通文字只有进了对话模式才拦
    if (!hashed && !isToggle && !isExit && !modeNow)
        return false;

    // 下面要动界面和上下文 —— 必须回 GUI 线程
    if (QThread::currentThread() != qApp->thread()) {
        const QString u = user, sid = sendId, body = text, mid = msgid;
        QMetaObject::invokeMethod(this, [this, appid, type, u, sid, body, mid]() {
            qqOnIncoming(appid, type, u, sid, body, mid);
        }, Qt::QueuedConnection);
        return true;                                   // 已收下（回包在 GUI 线程里做）
    }

    // 哪来的回哪去：群消息 sendId 就是群号，私聊就是对方 openid。
    // 顺手把 msgid 挂上 —— 群里要靠它做被动回复（省主动消息额度）。
    m_qqSendId   = sendId;
    m_qqSendType = type;
    if (!msgid.isEmpty()) {
        m_qqLastMsgId   = msgid;
        m_qqLastMsgMs   = QDateTime::currentMSecsSinceEpoch();
        m_qqPassiveLeft = 4;
    }
    // sendId 也是认人的一种写法（私聊里它和 union_openid 未必相同）→ 登记一次，
    // 免得「兜底被吞」这件事只对得上其中一种 id
    qqSyncOwn();

    // ── 开关 ──
    if (isToggle || isExit) {
        const bool now = isExit ? false : !g_config.value(QStringLiteral("ai_qq_mode")).toBool(false);
        g_config[QStringLiteral("ai_qq_mode")] = now;
        // 对话模式一开，**这个人**私聊的「未命中兜底」就该让路（botnomsg 读它）
        qqSyncOwn();
        saveConfig();
        qqUpdateState();
        if (now) {
            // 进来先把「现在在哪个对话 + 能发什么指令」交代清楚，省得手机上全靠猜
            QString reply = QStringLiteral(
                "已进入对话模式 ✅ 之后你发的每句话都直接交给 AI。\n"
                "当前项目：%1\n"
                "当前对话：%2\n\n");
            reply = reply.arg(m_dir.isEmpty() ? QStringLiteral("(还没选)")
                                              : sessionFolderName(m_dir, QString()))
                         .arg(m_sessionId.isEmpty()
                                  ? QStringLiteral("(还没开，发 [#新对话]() 建一条)")
                                  : QStringLiteral("[%1]()").arg(qqMdSafe(
                                        m_sessionTitle.isEmpty() ? m_sessionId : m_sessionTitle)));
            qqSendText(reply + qqCmdHelp());
        } else {
            qqSendText(QStringLiteral("已退出对话模式，消息恢复按指令处理。\n"
                                      "想再进来就发 [#切换对话模式]()"));
        }
        addTextEvent(MessageType::AI,
                     now ? QStringLiteral("📱 QQ 进入对话模式（%1）").arg(sendId.left(10))
                         : QStringLiteral("📱 QQ 退出对话模式"));
        return true;
    }

    // ── 转发内容开关：#屏蔽思考 / #显示思考 / #屏蔽工具 / #显示工具 / #转发设置 ──
    // 只管 QQ 上发不发（电脑端不受影响）；配置存 g_config（ai_qq_show_think / ai_qq_show_tools，默认 true）。
    {
        const QString k = hashed ? cmd.mid(1).simplified() : QString();
        const bool aboutThink = k.contains(QStringLiteral("思考"));
        const bool aboutTools = k.contains(QStringLiteral("工具"));
        const bool statusCmd = (k == QStringLiteral("转发设置") || k == QStringLiteral("显示设置")
                                || k == QStringLiteral("当前设置") || k == QStringLiteral("转发内容"));
        if (aboutThink || aboutTools || statusCmd) {
            const bool wantOff = k.contains(QStringLiteral("屏蔽")) || k.contains(QStringLiteral("隐藏"))
                                 || k.contains(QStringLiteral("关闭")) || k.contains(QStringLiteral("关掉"))
                                 || k.contains(QStringLiteral("不看")) || k.contains(QStringLiteral("别发"))
                                 || k.contains(QStringLiteral("不发"));
            const bool wantOn = k.contains(QStringLiteral("显示")) || k.contains(QStringLiteral("开启"))
                                || k.contains(QStringLiteral("打开")) || k.contains(QStringLiteral("恢复"))
                                || k.contains(QStringLiteral("发送")) || k.contains(QStringLiteral("允许"));
            const bool changed = wantOff || wantOn;
            const bool showWant = wantOff ? false : true;     // 「不发送」同时含两个词时按关处理
            if (changed) {
                if (aboutThink) g_config[QStringLiteral("ai_qq_show_think")] = showWant;
                if (aboutTools) g_config[QStringLiteral("ai_qq_show_tools")] = showWant;
                saveConfig();
            }
            const bool thinkOn = g_config.value(QStringLiteral("ai_qq_show_think")).toBool(true);
            const bool toolsOn = g_config.value(QStringLiteral("ai_qq_show_tools")).toBool(true);
            QString msg;
            if (changed) {
                if (aboutThink)
                    msg += showWant ? QStringLiteral("✅ 已恢复发送深度思考。\n")
                                    : QStringLiteral("✅ 已屏蔽深度思考（QQ 里不再发 🧠 思考那段）。\n");
                if (aboutTools)
                    msg += showWant ? QStringLiteral("✅ 已恢复发送工具调用提示。\n")
                                    : QStringLiteral("✅ 已屏蔽工具调用提示（QQ 里不再发 🔧 摘要和跑的代码）。\n");
                msg += QLatin1Char('\n');
            }
            msg += QStringLiteral("当前 QQ 转发内容：\n"
                                  "- 深度思考：%1\n"
                                  "- 工具调用提示：%2\n"
                                  "（正文、图片、命令确认始终会发；屏蔽只影响 QQ，电脑端照常显示）")
                       .arg(thinkOn ? QStringLiteral("发送（[#屏蔽思考]() 关掉）")
                                    : QStringLiteral("已屏蔽（[#显示思考]() 恢复）"),
                            toolsOn ? QStringLiteral("发送（[#屏蔽工具]() 关掉）")
                                    : QStringLiteral("已屏蔽（[#显示工具]() 恢复）"));
            qqSendText(msg);
            return true;
        }
    }

    // ── 工作台指令（这几个不弹框，直接做）──
    // 指令统一跟 "#xxx" 比；head 传不带 # 的指令名，参数取 # + head 之后那截
    auto argAfter = [&cmd](const QString &head) {
        return cmd.mid(1 + head.size()).trimmed();
    };

    if (cmd == QStringLiteral("#新对话") || cmd == QStringLiteral("#新会话")
        || cmd == QStringLiteral("#新建对话")) {
        if (m_stream || m_run || m_drawing) { qqSendText(QStringLiteral("⚠ 还在跑，等这一轮结束再开新对话。")); return true; }
        if (m_dir.isEmpty()) { qqSendText(QStringLiteral("⚠ 还没选插件目录，先发 [#指定文件夹 插件名]()")); return true; }
        newChat();
        qqSendText(QStringLiteral("✅ 新对话开好了（目录不变），接着说要做什么就行。"));
        return true;
    }

    // ── 会话：列出来 / 切过去 ──
    // 手机上点不到左栏那棵树，只能给序号；序号按「最近改过的排前面」现算，
    // 所以 [#对话列表]() 里看到的 N 和 [#切换对话 N]() 用的是同一套顺序，不会错位。
    if (cmd == QStringLiteral("#对话列表") || cmd == QStringLiteral("#会话列表")
        || cmd == QStringLiteral("#列出对话")) {
        const QVector<QqSessRow> rows = qqSessionRows(sessionsDir(), m_dir, 12);
        if (rows.isEmpty()) {
            qqSendText(m_dir.isEmpty()
                           ? QStringLiteral("还没选插件目录，也没有历史对话。\n先发 [#指定文件夹 插件名]()")
                           : QStringLiteral("这个插件还没有历史对话。\n发 [#新对话]() 或直接说要做什么。"));
            return true;
        }
        QString s = QStringLiteral("最近的对话%1：")
                        .arg(m_dir.isEmpty() ? QString()
                                             : QStringLiteral("（%1）").arg(sessionFolderName(m_dir, QString())));
        for (int i = 0; i < rows.size(); ++i) {
            const bool cur = QFileInfo(rows[i].file).completeBaseName() == m_sessionId;
            QString tail = rows[i].count > 0
                               ? QStringLiteral(" · %1 条").arg(rows[i].count) : QString();
            if (cur) tail += QStringLiteral("  ← 当前");
            // 序号放链接外面；链接文字 = 标题，点它真正发出去的是 #切换对话 N
            // （以前写成 [1 标题]()：空目标会把方括号里的「1 标题」当指令发，不带 # 又会被当聊天内容）
            s += QLatin1Char('\n') + QString::number(i + 1) + QLatin1Char(' ')
               + QStringLiteral("[") + qqMdSafe(rows[i].title) + QStringLiteral("](#切换对话 ")
               + QString::number(i + 1) + QLatin1Char(')') + tail;
        }
        s += QStringLiteral("\n\n发 [#切换对话 2]() 切过去（也可以直接发 #切换对话 标题里的字）。"
                            "换插件用 [#文件夹列表]()。");
        qqSendText(s);
        return true;
    }

    if (cmd.startsWith(QStringLiteral("#切换对话")) || cmd.startsWith(QStringLiteral("#选对话"))
        || cmd.startsWith(QStringLiteral("#打开对话"))) {
        if (m_stream || m_run || m_drawing) {
            qqSendText(QStringLiteral("⚠ 还在跑，等这一轮结束再切会话（发 [#中断]() 可以打断）。"));
            return true;
        }
        QString arg = cmd.mid(1);
        for (const QString &head : {QStringLiteral("切换对话"), QStringLiteral("选对话"),
                                    QStringLiteral("打开对话")})
            if (arg.startsWith(head)) { arg = arg.mid(head.size()).trimmed(); break; }

        const QVector<QqSessRow> rows = qqSessionRows(sessionsDir(), m_dir, 0);
        QString file, hit;
        if (!arg.isEmpty()) {
            bool okNum = false;
            const int idx = arg.toInt(&okNum);
            if (okNum) {
                if (idx >= 1 && idx <= rows.size()) {
                    file = rows[idx - 1].file;
                    hit  = rows[idx - 1].title;
                }
            } else {
                for (const QqSessRow &r : rows) {
                    if (r.title.contains(arg, Qt::CaseInsensitive)) { file = r.file; hit = r.title; break; }
                }
            }
        }
        if (file.isEmpty()) {
            qqSendText(arg.isEmpty() ? QStringLiteral("发 [#对话列表]() 看序号，或 [#切换对话 2]()")
                                     : QStringLiteral("没找到「%1」。发 [#对话列表]() 看看现有的").arg(arg));
            return true;
        }
        if (QFileInfo(file).completeBaseName() == m_sessionId) {
            qqSendText(QStringLiteral("已经是这条了：[%1]()").arg(qqMdSafe(hit)));
            return true;
        }

        // QQ 那边没人点「确定」：让 openSession 别弹框，出问题把原因发回去
        m_qqNoDialog = true;
        m_qqNoDialogErr.clear();
        openSession(file);
        m_qqNoDialog = false;
        if (!m_qqNoDialogErr.isEmpty()) {
            qqSendText(QStringLiteral("⚠ ") + m_qqNoDialogErr);
            m_qqNoDialogErr.clear();
            return true;
        }
        QString ok = QStringLiteral("✅ 已切到对话：[%1]()").arg(qqMdSafe(m_sessionTitle.isEmpty() ? hit : m_sessionTitle));
        if (!m_dir.isEmpty())
            ok += QStringLiteral("\n📁 %1").arg(QDir::toNativeSeparators(aiDirToStore(m_dir)));
        qqSendText(ok);
        return true;
    }

    // ── 文件夹列表 ──
    // 和 [#指定文件夹 N]() 共用同一份清单/同一套顺序（都是 qqPluginDirPaths）。
    if (cmd == QStringLiteral("#文件夹列表") || cmd == QStringLiteral("#列出文件夹")
        || cmd == QStringLiteral("#目录列表") || cmd == QStringLiteral("#插件列表")
        || cmd == QStringLiteral("#文件夹")) {
        const QStringList paths = qqPluginDirPaths(m_dir);
        if (paths.isEmpty()) {
            qqSendText(QStringLiteral("没找到插件文件夹（exe 下的 plugins / plugin 都没有子目录）。\n"
                                      "发 [#新建插件 名字]() 建一个。"));
            return true;
        }
        const QString key = normPlugDir(m_dir);
        QString s = QStringLiteral("插件文件夹（发 [#指定文件夹 2]() 或 [#指定文件夹 名字]() 切过去）：");
        for (int i = 0; i < paths.size(); ++i) {
            const bool cur = !key.isEmpty() && normPlugDir(paths[i]) == key;
            s += QLatin1Char('\n') + QString::number(i + 1) + QLatin1Char(' ')
               + QStringLiteral("[") + qqMdSafe(QFileInfo(paths[i]).fileName())
               + QStringLiteral("](#指定文件夹 ") + QString::number(i + 1) + QLatin1Char(')')
               + (cur ? QStringLiteral("  ← 当前") : QString());
        }
        if (!m_dir.isEmpty() && !paths.contains(QDir::cleanPath(QDir(m_dir).absolutePath())))
            s += QStringLiteral("\n（当前用的是列表外的目录：%1）")
                     .arg(QDir::toNativeSeparators(aiDirToStore(m_dir)));
        qqSendText(s);
        return true;
    }

    if (cmd.startsWith(QStringLiteral("#新建插件"))) {
        if (m_stream || m_run || m_drawing) { qqSendText(QStringLiteral("⚠ 还在跑，等这一轮结束再建。")); return true; }
        const QString name = argAfter(QStringLiteral("新建插件"));
        if (name.isEmpty()) {
            qqSendText(QStringLiteral("用法：[#新建插件 文件夹名]()\n（建在当前插件所在目录下，然后切过去）"));
            return true;
        }
        QString err;
        if (!newPluginNamed(name, &err)) {
            qqSendText(QStringLiteral("⚠ 没建成：") + err);
            return true;
        }
        qqSendText(QStringLiteral("✅ 建好了并切过去了：%1\n直接说要做什么，我在这写代码。")
                       .arg(QDir::toNativeSeparators(aiDirToStore(m_dir))));
        return true;
    }

    // 三个别名长度不同（4/5/5 字），必须按**真正命中的那个头**去截，否则少一个字就切歪
    QString dirHead;
    if (cmd.startsWith(QStringLiteral("#指定文件夹")))      dirHead = QStringLiteral("#指定文件夹");
    else if (cmd.startsWith(QStringLiteral("#切换插件")))   dirHead = QStringLiteral("#切换插件");
    else if (cmd.startsWith(QStringLiteral("#打开文件夹"))) dirHead = QStringLiteral("#打开文件夹");

    if (!dirHead.isEmpty()) {
        if (m_stream || m_run || m_drawing) { qqSendText(QStringLiteral("⚠ 还在跑，等这一轮结束再切目录。")); return true; }
        QString name = cmd.mid(dirHead.size()).trimmed();
        // 给的是序号就按 [#文件夹列表]() 那套顺序取（手机上手打中文太费劲）
        if (!name.isEmpty()) {
            bool okNum = false;
            const int idx = name.toInt(&okNum);
            if (okNum) {
                const QStringList paths = qqPluginDirPaths(m_dir);
                if (idx < 1 || idx > paths.size()) {
                    qqSendText(QStringLiteral("没有第 %1 个。发 [#文件夹列表]() 看看序号。").arg(idx));
                    return true;
                }
                name = paths[idx - 1];
            }
        }
        if (name.isEmpty()) {
            // 没给名字：把现有插件文件夹列出来（带序号），省得用户猜
            const QStringList paths = qqPluginDirPaths(m_dir);
            QString hint = QStringLiteral("用法：[#指定文件夹 2]()（序号）或 [#指定文件夹 名字]()");
            if (!paths.isEmpty()) {
                const QString key = normPlugDir(m_dir);
                hint += QStringLiteral("\n\n插件文件夹：");
                for (int i = 0; i < paths.size(); ++i) {
                    const bool cur = !key.isEmpty() && normPlugDir(paths[i]) == key;
                    hint += QLatin1Char('\n') + QString::number(i + 1) + QLatin1Char(' ')
                          + QStringLiteral("[") + qqMdSafe(QFileInfo(paths[i]).fileName())
                          + QStringLiteral("](#指定文件夹 ") + QString::number(i + 1) + QLatin1Char(')')
                          + (cur ? QStringLiteral("  ← 当前") : QString());
                }
            }
            qqSendText(hint);
            return true;
        }
        QString err;
        if (!switchDirTo(name, &err)) {
            qqSendText(QStringLiteral("⚠ 没切过去：") + err);
            return true;
        }
        qqSendText(QStringLiteral("✅ 切到：%1").arg(QDir::toNativeSeparators(aiDirToStore(m_dir))));
        return true;
    }

    // ── 到这里还是 # 开头的 = 指令没认出来（打错了 / 记混了）──
    // 不能顺手当对话内容发给 AI —— 那既费钱又容易让模型去"解释"指令，直接回清单。
    if (hashed) {
        qqSendText(QStringLiteral("没这条指令：%1\n"
                                  "（想把这句当对话内容发给 AI，去掉开头的 # 就行）\n\n")
                       .arg(qqMdSafe(cmd.mid(1))) + qqCmdHelp());
        return true;
    }

    // ── 其余都当 AI 对话内容 ──
    if (text.isEmpty()) return true;

    QString say = text;

    // QQ 发来的文件：[file,name=xx,url=https://...] → 下到 tmp/ai_qq/files/<文件名>。
    // 只发文件（后面没正文）→ 只保存 + 把路径攒进 m_qqPendingFiles，**不触发 AI**；
    // 等真正提问时再把攒的路径拼到消息末尾一起带过去。
    if (say.contains(QStringLiteral("[file"))) {
        QStringList got, fnotes;
        say = qqLocalizeFiles(say, &got, &fnotes);
        if (!fnotes.isEmpty()) qqSendText(fnotes.join(QLatin1Char('\n')));
        bool pendingAdded = false;
        for (const QString &p : got)
            if (!m_qqPendingFiles.contains(p)) { m_qqPendingFiles << p; pendingAdded = true; }
        if (pendingAdded) saveSessionNow();      // 立刻写进会话文件（qq_pending_files），重启/切回还在
        if (say.trimmed().isEmpty()) {
            if (!got.isEmpty()) {
                QString ack = QStringLiteral("📎 已收到文件并保存（先攒着，接着发问题时会自动带上）：");
                for (const QString &p : got)
                    ack += QStringLiteral("\n- ") + QDir::toNativeSeparators(p);
                qqSendText(ack);
            }
            return true;
        }
    }

    if (m_dir.isEmpty()) {
        qqSendText(QStringLiteral("还没选插件目录。先发 [#指定文件夹 插件名]() 或 [#新建插件 名字]()。"));
        return true;
    }

    // QQ 发来的图：[image,name=xx,url=https://...] → 下到 tmp/ai_qq/ 换成 ![](本地路径)，
    // 后面 climg 会把它压成 image_url 放进上下文（跟粘贴/加图片走同一条路）。
    // 下载过程不吱声（用户要求：别回「收到图片正在下载」这种话），只有真下不下来才说一句。
    if (say.contains(QStringLiteral("[image"))) {
        QStringList notes;
        say = qqLocalizeImages(say, &notes);
        if (!notes.isEmpty()) qqSendText(notes.join(QLatin1Char('\n')));
        if (say.trimmed().isEmpty()) return true;
    }

    // 之前只发文件攒下来的路径，跟着这次真正的问题一起带进去（带完就清空）
    if (!m_qqPendingFiles.isEmpty()) {
        QString note = QStringLiteral("\n\n【QQ发来的文件，已保存在本机，可用 read_file 查看】");
        for (const QString &p : m_qqPendingFiles)
            note += QStringLiteral("\n- ") + QDir::toNativeSeparators(p);
        say += note;
        m_qqPendingFiles.clear();
        saveSessionNow();      // 会话文件里的待带列表同步清空，别让重启后又带一遍
    }

    if (m_stream || m_run || m_drawing) {
        // 忙 → 排队（沿用输入框那套 addmsg，下一轮请求自动带上）
        addmsg += say + QLatin1Char('\n');
        m_qqQueued = true;
        qqSendText(QStringLiteral("⏳ 上一轮还在跑，这条已排队，跑完自动接着处理。"));
        return true;
    }

    m_qqFromQq = true;                              // 这一串请求的回复要发回 QQ
    m_qqTools.clear();
    m_qqCode.clear();
    m_qqImages.clear();
    onSendMessage_stream(say);
    return true;
}

// QQ 指令用的「不弹框」新建插件
bool AppWindow::newPluginNamed(const QString &rawName, QString *err)
{
    auto fail = [err](const QString &m) { if (err) *err = m; return false; };

    const QString name = rawName.trimmed();
    if (name.isEmpty()) return fail(QStringLiteral("名字是空的"));
    if (name == QLatin1String(".") || name == QLatin1String(".."))
        return fail(QStringLiteral("「%1」不能当文件夹名").arg(name));
    const QString bad = QStringLiteral("\\/:*?\"<>|");
    for (const QChar &c : name)
        if (bad.contains(c)) return fail(QStringLiteral("名字里不能有 \\ / : * ? \" < > |"));

    // 和「＋ 新建插件」同一套落点：当前插件目录的上一级，没有就程序目录/plugins
    QString base;
    if (!m_dir.isEmpty())
        base = QFileInfo(QDir(m_dir).absolutePath()).absolutePath();
    if (base.isEmpty() || !QDir(base).exists()) {
        const QString appPlugins = QCoreApplication::applicationDirPath() + QStringLiteral("/plugins");
        base = QDir(appPlugins).exists() ? appPlugins : QCoreApplication::applicationDirPath();
    }

    const QString target = QDir(base).filePath(name);
    if (!QDir(target).exists() && !QDir().mkpath(target))
        return fail(QStringLiteral("建不了文件夹 %1（检查路径和权限）")
                        .arg(QDir::toNativeSeparators(target)));

    return switchDirTo(target, err);
}

// QQ 指令用的「不弹框」切目录：先当路径，不行再按名字在 plugins/plugin/当前父目录里找
bool AppWindow::switchDirTo(const QString &rawPath, QString *err)
{
    QString p = rawPath.trimmed();
    if (p.isEmpty()) { if (err) *err = QStringLiteral("路径是空的"); return false; }
    p.replace(QLatin1Char('\\'), QLatin1Char('/'));

    QDir d(p);
    if (!d.exists()) {
        QStringList roots;
        roots << QCoreApplication::applicationDirPath() + QStringLiteral("/plugins")
              << QCoreApplication::applicationDirPath() + QStringLiteral("/plugin");
        if (!m_dir.isEmpty())
            roots << QFileInfo(QDir(m_dir).absolutePath()).absolutePath();

        bool found = false;
        for (const QString &r : roots) {
            const QString cand = QDir(r).filePath(p);
            if (QDir(cand).exists()) { d = QDir(cand); found = true; break; }
        }
        if (!found) {
            if (err) *err = QStringLiteral("找不到这个文件夹：%1").arg(rawPath);
            return false;
        }
    }

    // 和 openFolder() 同一套「换目录 = 换上下文」的重置
    m_dir = d.absolutePath();
    if (!m_dir.endsWith('/')) m_dir += '/';

    g_config["aicode_dir"] = aiDirToStore(m_dir);
    m_prompt_tokens = 0;
    m_completion_tokens = 0;
    m_prompt_tokens_details = 0;
    m_prompt_tokens2 = 0;
    m_completion_tokens2 = 0;
    m_prompt_tokens_details2 = 0;
    m_lastPromptTokens = 0;
    m_lastCompletionTokens = 0;
    m_lastSentMsgCount = 0;
    m_lastChatMs = 0;
    saveConfig();

    m_sessionId.clear();
    m_sessionTitle.clear();
    updatePathLabel();
    Folder();
    return true;
}

void AppWindow::clearChat()
{
    if(m_dir.isEmpty()) return;
    if(m_stream)
    {
        QMessageBox::warning(this,"无法清空","清空上下文需要 等ai请求接收才能清空 请点击中断后再试试");
        return;
    }

    // 笔记也会进下一轮上下文，所以清空前问清楚：
    // 只清对话却留着笔记，表现就是「清空了但 AI 还记得」，很容易以为没清干净
    bool wipeNote = false;
    const int noteLen = readNoteForPrompt(0).size();
    if (noteLen > 0) {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Question);
        box.setWindowTitle(QStringLiteral("清空上下文"));
        box.setText(QStringLiteral(
            "会清掉：这轮对话、插件目录里的 ai对话.json、左边这条会话记录。\n\n"
            "AI笔记.md 里还有 %1 字符的笔记。它不在上下文里，但 AI 仍能用 read_file 读到——要不要一起删？").arg(noteLen));
        QPushButton *onlyChat = box.addButton(QStringLiteral("只清对话"), QMessageBox::AcceptRole);
        QPushButton *withNote  = box.addButton(QStringLiteral("连笔记一起清"), QMessageBox::DestructiveRole);
        box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() != onlyChat && box.clickedButton() != withNote) return;
        wipeNote = (box.clickedButton() == withNote);
    }

    // 1. 内存 + 插件目录那份
    sxw.remove("messages");
    sxw.remove("usage");          // 用量一起归零，不然重开会话又把旧数字读回来
    m_qqPendingFiles.clear();     // QQ 攒着待带的文件一起清掉
    sxw.remove("qq_pending_files");
    W_file(m_dir+"/ai对话.json",QJsonDocument(sxw).toJson(QJsonDocument::Indented));

    // 2. 左边那条会话记录：文件删掉、id 清掉
    //    不然它一直挂在列表里，点一下就原样把上下文装回来（之前就是漏了这一步）
    if (!m_sessionId.isEmpty()) {
        QFile::remove(sessionsDir() + QLatin1Char('/') + m_sessionId + QStringLiteral(".json"));
        m_sessionId.clear();
        m_sessionTitle.clear();
    }
    rememberSessionId(m_dir, QString());     // 清单里也别再记着它

    // 3. 笔记（用户选了才删）
    if (wipeNote) QFile::remove(aiNoteFile(m_dir));

    clearStream();

    // 清空 = 重新计量，别让上一轮的累计挂在状态条上
    m_prompt_tokens = 0;
    m_completion_tokens = 0;
    m_prompt_tokens_details = 0;
    m_lastUsageRaw.clear();
    m_lastPromptTokens = 0;
    m_lastCompletionTokens = 0;
    m_lastSentMsgCount = 0;
    m_lastChatMs = 0;
    updateTokenStatus();

    reloadHistory();

    QString msg = QStringLiteral("上下文已清空，这次的会话记录也从左边删掉了。");
    if (wipeNote)
        msg += QStringLiteral("AI笔记.md 一起删了，下一轮完全从零开始。");
    else if (noteLen > 0)
        msg += QStringLiteral("AI笔记.md 还留着（%1 字符），AI 想读的时候能读到；要删就再点一次「清空」。").arg(noteLen);
    addTextEvent(MessageType::AI, msg);
}

// 把「思考强度」写进请求体（只动发出去的那份拷贝，不写回 sxw / 会话文件）
//   g_config["ai_think_effort"]: default(不发) / off / low / medium / high / max
//   DeepSeek：开关走 thinking.type，强度走 reasoning_effort（low/high/max）
//   其它 OpenAI 兼容接口：只发 reasoning_effort（off 发 none）
static void applyThinkEffort(QJsonObject &body, const QString &model)
{
    const QString eff = g_config.value(QStringLiteral("ai_think_effort")).toString().trimmed().toLower();
    body.remove(QStringLiteral("reasoning_effort"));
    body.remove(QStringLiteral("thinking"));
    if (eff.isEmpty() || eff == QLatin1String("default")) return;

    const bool ds = model.contains(QLatin1String("deepseek"), Qt::CaseInsensitive);
    if (eff == QLatin1String("off")) {
        if (ds) {
            QJsonObject t;
            t[QStringLiteral("type")] = QStringLiteral("disabled");
            body[QStringLiteral("thinking")] = t;
        } else {
            body[QStringLiteral("reasoning_effort")] = QStringLiteral("none");
        }
        return;
    }
    if (eff != QLatin1String("low") && eff != QLatin1String("medium")
        && eff != QLatin1String("high") && eff != QLatin1String("max")) return;

    body[QStringLiteral("reasoning_effort")] = eff;
    if (ds) {
        QJsonObject t;
        t[QStringLiteral("type")] = QStringLiteral("enabled");
        body[QStringLiteral("thinking")] = t;
    }
}

QString AppWindow::Ai_posts(const QString &model) //内部使用请勿公开
{
    QString err;
    for ( const auto &m : std::as_const(ai_ui->modelList))
    {
        if(m.name==model)
        {
            sxw["model"] = m.name;
            int kswz = m.enabledInterfaceIndices.size();
            for(int i = 0;i<kswz;++i)//接口循环
            {
                //模型开始下标 原子+1
                int jk= model_index % m.enabledInterfaceIndices.size();//实时获取
                model_index++;
                auto &key = ai_ui->globalInterfaces[jk].keys;
                int len = key.size();
                for(int i2=0;i2< len;++i2)
                {
                    int index =  ai_ui->globalInterfaces[jk].key_index++;
                    index = index % len;
                    if(qxzd) return QString();
                    QString text =  Ai_post(ai_ui->globalInterfaces[jk].url,key[index].key,err);
                    if(text.isEmpty()) continue;
                    return text;
                }

            }
            return err;
        }
    }

    return "未找到："+model+" 模型 请重新打开本页面";
}

void AppWindow::onSendMessage(const QString &text)
{
    if(m_run)
    {
        qxzd = true;
        return ;
    }
    if(m_dir.isEmpty())
    {
        QMessageBox::warning(this, "", "请先打开一个文件夹，因为本 AI 对话会涉及操作文件");
        return;
    }
    m_run = true;
    updateSendBtn();          // 忙起来了：输入框空着就是「中断」
    // 2. 界面显示用户消息
    addMessage(text,  MessageType::User);


    if (sxw.contains("messages") && sxw["messages"].isArray()) {
        init_system(text);
    } else {
        // 如果 sxw 还没有 messages 数组，则直接创建一个新的
        QJsonArray msgs;

        // 1. 先添加系统提示词（必须用独立的 QJsonObject）
        if (!g_system.isEmpty()) {
            QJsonObject systemMsg;
            systemMsg["role"] = "system";
            systemMsg["content"] = buildSystemPrompt();
            msgs.append(systemMsg);
        }

        msgs.append(climg(text));

        sxw["messages"] = msgs;
    }
    // ⚠ 这里以前有两行从 QQ bot 链路抄过来的"省 token"策略：
    //     ai_ui->trimToolResponses(sxw, 5, 64);        // 较早的工具返回截到 64 字符
    //     ai_ui->trimContextByMessageCount(sxw, 128);  // 非 system 消息只留最近 128 条
    //   对工作台是有害的：① 128 条一到，就把最老的**整条消息**删掉 —— 带图的 user 消息
    //   就这么消失，表现成"图床的图也被卸载了"；② 工具返回截成 64 字符，AI 相当于失忆。
    //   现在由 maybeCompressContext()（按真实 token 预算、保留最近 8 条、整组删工具轮）统一接管，
    //   单条大小由 clampToolResult 卡。这两行不要再加回来。
    QString model = modelCombo->currentText();
    sxw["tools"] = m_fun;
    m_execThread = QThread::create([this, model]() {
        QString aiReply = Ai_posts(model);
         addMessage(aiReply, MessageType::AI);
        QMetaObject::invokeMethod(this, [this, aiReply]() {
            // 原样落盘（不再 removeimg() —— 轮末剥图会把历史消息改掉，
            // 文件就和刚发出去的请求对不上，切会话回来前缀缓存整段 miss；剥图改到下一轮组请求前做）
            saveSessionNow();
            m_run=false;
            qxzd=false;
            updateSendBtn();
            m_execThread->deleteLater();
            m_execThread = nullptr;
        }, Qt::QueuedConnection);
    });
    m_execThread->start();
}



QJsonObject AppWindow::climg(const QString &text)
{
    // 正则匹配所有 ![img](路径)
    QRegularExpression re(R"(!\[.*?\]\(([^)]+)\))");
    QRegularExpressionMatchIterator it = re.globalMatch(text);

    QStringList imagePaths;
    while (it.hasNext()) {
        QRegularExpressionMatch match = it.next();
        imagePaths.append(match.captured(1)); // 提取路径
    }



    // 构建 content 数组
    QJsonArray content;

    // 添加文本项（若非空）
    if (!text.isEmpty()) {
        QJsonObject textItem;
        textItem["type"] = "text";
        textItem["text"] = text;
        content.append(textItem);
    }

    // 添加图片项（每个路径作为 image_url）
    for (const QString &path : imagePaths) {
        // 走和 loadimg 同一条路：先压到 1280 长边，再优先传图床拿 URL。
        // 以前这里是把原图整个 base64 塞进去 —— 一张 5MB 手机截图会把请求体顶到 7MB，
        // 而且这条消息每轮都跟着发（不像 loadimg 的图会滑出窗口）。
        const QString uri = imgToRefUri(path, nullptr, nullptr);
        if (uri.isEmpty()) continue;          // 读不到/不是图，别塞个空 url 让接口 400
        QJsonObject imageItem;
        imageItem["type"] = "image_url";
        QJsonObject imageUrlObj;
        imageUrlObj["url"] = uri;
        imageItem["image_url"] = imageUrlObj;
        content.append(imageItem);
    }

    // 组装完整的用户消息对象
    QJsonObject msgObj;
    msgObj["role"] = "user";
    msgObj["content"] = content;

    return msgObj;
}
// 上下文里现在一共挂着多少张图（loadimg 载入的 + 用户附的）。
// 一轮对话里 AI 可能连着调好几次 loadimg，每批 4 张累起来能把请求体撑到几十 MB，
// 所以要按「整轮总量」卡，而不是只卡一批。
static int countImagesInContext(const QJsonArray &msgs)
{
    int n = 0;
    for (const QJsonValue &v : msgs) {
        const QJsonObject m = v.toObject();
        const QJsonValue c = m.value(QStringLiteral("content"));
        if (!c.isArray()) continue;
        const QJsonArray parts = c.toArray();
        for (const QJsonValue &p : parts)
            if (p.toObject().value(QStringLiteral("type")).toString() == QLatin1String("image_url")) ++n;
    }
    return n;
}

// 上下文图片清理（函数名仍叫 removeimg，调用点不用改）。
// **按 uri 类型分两套策略** —— 这是关键，不要一刀切：
//   · data:image/...base64 → 每发一次请求就要把这几 MB 重传一遍，带宽小的用户几乎全耗在传图上
//     → **每轮收尾一律清空**（等于回到改动前的行为）。当轮已经用它答完了，清掉只影响下一轮。
//   · https://...（图床）→ 一条只有几十字节，留着不花带宽、只占 token
//     → 走滑动窗口：保留最近 kImgKeep 张，超了从最老的滑出去，跨轮还能回看。
// forceAll=true 只给「网关拉不到图、整轮请求失败」的兜底用 —— 那时连 URL 图也得全剥重发。
// ⚠ 只剥 image_url part，**不动任何文本**（改历史消息 = prompt 前缀缓存整段作废）。
static const int kImgKeep = 10;

void AppWindow::removeimg(bool forceAll)
{
    QJsonArray msgs = sxw["messages"].toArray();

    const auto urlOf = [](const QJsonObject &item) {
        return item.value(QStringLiteral("image_url")).toObject()
                   .value(QStringLiteral("url")).toString();
    };
    const auto isB64 = [](const QString &u) {
        return u.startsWith(QLatin1String("data:"), Qt::CaseInsensitive);
    };

    // URL 图只留最近 keepUrls 张；data: 图一张都不留（keepUrls 与之无关）
    const int keepUrls = forceAll ? 0 : kImgKeep;

    int urlTotal = 0;
    for (const QJsonValue &mv : std::as_const(msgs)) {
        const QJsonArray parts = mv.toObject().value(QStringLiteral("content")).toArray();
        for (const QJsonValue &pv : parts) {
            const QJsonObject it = pv.toObject();
            if (it.value(QStringLiteral("type")).toString() != QLatin1String("image_url")) continue;
            if (!isB64(urlOf(it))) ++urlTotal;
        }
    }
    int dropUrls = qMax(0, urlTotal - keepUrls);   // 超额的 URL 图从最老的开始剥

    bool changed = false;
    for (int i = 0; i < msgs.size(); ++i) {
        QJsonObject msg = msgs[i].toObject();
        if (!msg.value(QStringLiteral("content")).isArray()) continue;

        const QJsonArray content = msg["content"].toArray();
        QJsonArray newContent;
        int removed = 0;
        for (const QJsonValue &val : std::as_const(content)) {
            const QJsonObject item = val.toObject();
            if (item.value(QStringLiteral("type")).toString() != QLatin1String("image_url")) {
                newContent.append(item);
                continue;
            }
            const QString u = urlOf(item);
            if (isB64(u)) { ++removed; continue; }                   // base64：每轮重传几 MB，一律清
            if (dropUrls > 0) { --dropUrls; ++removed; continue; }   // 超额的 URL 图：最老的先走
            newContent.append(item);
        }
        if (removed == 0) continue;

        if (newContent.isEmpty()) {         // API 不接受空 content
            QJsonObject emptyText;
            emptyText["type"] = "text";
            emptyText["text"] = QString();
            newContent.append(emptyText);
        }
        msg["content"] = newContent;
        msgs[i] = msg;
        changed = true;
    }
    if (changed) sxw["messages"] = msgs;
}
void AppWindow::init_system(const QString &text)
{
    if(!text.isEmpty())
        removeimg();
    QJsonArray msgs = sxw["messages"].toArray();
    // ---- 2. 处理 system 消息 ----
    bool systemFound = false;
    for (int i = 0; i < msgs.size(); ++i) {
        QJsonObject msg = msgs[i].toObject();
        if (msg["role"].toString() == "system") {
            msg["content"] = buildSystemPrompt();
            msgs[i] = msg;
            systemFound = true;
            break;
        }
    }
    if (!systemFound && !g_system.isEmpty()) {
        QJsonObject systemMsg;
        systemMsg["role"] = "system";
        systemMsg["content"] = buildSystemPrompt();
        msgs.insert(0, systemMsg);
    }

    // ---- 3. 追加当前用户消息（包含图片） ----
    if (!text.isEmpty()) {
        msgs.append(climg(text));
        addMessage2(text, MessageType::User);
    }

    sxw["messages"] = msgs;
}

// 上下文压缩（发请求前调）。默认阈值 300k token 估算值：
//   g_config["ai_ctx_budget"]    触发线，默认 300000
//   g_config["ai_ctx_keep"]      末尾保留的原始消息条数（保护正在用的工具轮），默认 8（至少 4）
//   g_config["ai_ctx_cache_ttl"] 前缀缓存有效期（分钟），默认 10；0 = 关闭「超时压缩」
// 压缩内容：清较早的工具调用/返回（assistant 带正文就只剥 tool_calls）、正文只留最近 128 条。
// 压到目标的 70%，留 30% 余量给后续增长，避免每轮都压、越压越碎。
// 另外：距上次真正发请求超过 ai_ctx_cache_ttl 分钟 → 服务商前缀缓存已过期，
//       下一次请求本来就要整段重算，这时即使没超预算也顺手压一次（压到当前 70%）。
// forceBudget > 0：不读配置，直接按它压（网关已经报超限、配置的阈值比真实窗口大时用）。
bool AppWindow::maybeCompressContext(int forceBudget)
{
    if (!sxw.contains(QStringLiteral("messages")) || !sxw[QStringLiteral("messages")].isArray())
        return false;

    int budget = forceBudget > 0
                     ? forceBudget
                     : g_config.value(QStringLiteral("ai_ctx_budget")).toInt(300000);
    if (budget < 20000) budget = 20000;              // 填错也别把上下文压没
    const int keepRecent = qMax(4, g_config.value(QStringLiteral("ai_ctx_keep")).toInt(8));
    const int cacheTtlMin = g_config.value(QStringLiteral("ai_ctx_cache_ttl")).toInt(10);
    const qint64 idleMs = (m_lastChatMs > 0)
                              ? (QDateTime::currentMSecsSinceEpoch() - m_lastChatMs) : 0;
    const bool cacheExpired = cacheTtlMin > 0 && m_lastChatMs > 0
                              && idleMs > static_cast<qint64>(cacheTtlMin) * 60 * 1000;

    QJsonArray msgs = sxw["messages"].toArray();
    qint64 estAll = estContextTokens(msgs, buildSystemPrompt());

    // 真实基线优先：服务端每轮回报的 prompt_tokens 就是「上次那批消息 + system + tools」的实际大小，
    // 比字符估算准得多（各家分词器差别大，估算能差 1.5~2 倍）。
    // 补上自那次请求之后新增消息的估算，就是当前体量的最好近似；再与纯估算取大值，宁早压不晚压。
    // 条数变少（压缩过 / 刚切换会话）时旧基线失效，直接退回纯估算。
    qint64 total = estAll;
    if (m_lastPromptTokens > 0 && m_lastSentMsgCount > 0 && m_lastSentMsgCount <= msgs.size()) {
        qint64 tail = 0;
        for (int i = m_lastSentMsgCount; i < msgs.size(); ++i)
            tail += estMsgTokens(msgs.at(i).toObject());
        const qint64 realBased = static_cast<qint64>(m_lastPromptTokens) + m_lastCompletionTokens + tail;
        // 基线可能是别的会话留下的（切会话、外部改了存档）：和估算差 3 倍以上就不信它，
        // 否则切到短会话时会拿上一个会话的 250k 当真，一进来就误压。
        if (realBased <= estAll * 3 && realBased * 3 >= estAll)
            total = qMax(realBased, estAll);
    }
    // 没到线、缓存也没过期：一个字都不改，缓存原样命中
    if (total <= budget && !cacheExpired) return false;

    // 目标：超预算压到预算的 70%；只是缓存过期（本来没超预算）压到当前消息估算的 70%
    // （compressContext 内部也是按 estMsgTokens 算的，用 estAll 才对得上账）
    const qint64 target = (total > budget)
                              ? static_cast<qint64>(budget) * 7 / 10
                              : estAll * 7 / 10;

    // 压缩是**永久删除**，先留一份完整历史。只在第一次写、之后不覆盖 ——
    // 保留下来的永远是最完整的那份，回头想查还能查。
    const QString bak = m_dir + QStringLiteral("/ai对话.完整历史.json");
    if (!QFileInfo::exists(bak)) W_file(bak, QJsonDocument(sxw).toJson());

    int dropped = compressContext(msgs, target, keepRecent);

    // 保护区太大时，把保留条数减半再试一次
    qint64 after = 0;
    for (const QJsonValue &v : std::as_const(msgs)) after += estMsgTokens(v.toObject());
    if (after > target && keepRecent > 4) {
        dropped += compressContext(msgs, target, 4);
        after = 0;
        for (const QJsonValue &v : std::as_const(msgs)) after += estMsgTokens(v.toObject());
    }
    if (dropped <= 0) return false;

    // 旧的压缩说明先清掉，避免反复触发时越堆越多（它自己也是"被压缩的历史"）
    for (int i = msgs.size() - 1; i >= 0; --i) {
        const QJsonObject o = msgs.at(i).toObject();
        if (o.value(QStringLiteral("role")).toString() == QLatin1String("user")
            && o.value(QStringLiteral("content")).toString()
                   .startsWith(QStringLiteral("[上下文压缩]"))) {
            msgs.removeAt(i);
        }
    }

    // 补一句说明，插在 system 后面：模型得知道自己看到的是半截历史，
    // 否则它会拿残缺记录硬答（甚至编造被删掉的工具返回值）。
    QJsonObject note;
    note[QStringLiteral("role")] = QStringLiteral("user");
    note[QStringLiteral("content")] = QStringLiteral(
        "[上下文压缩] 为节省窗口，前面 %1 条较早的工具调用及其返回（以及超量的旧正文）已被清理；"
        "用户和 AI 的对话正文保留最近 128 条。需要被清掉的工具结果请重新执行对应工具，不要凭记忆编造。")
        .arg(dropped);
    const int at = (!msgs.isEmpty()
                    && msgs.at(0).toObject().value(QStringLiteral("role")).toString()
                           == QLatin1String("system")) ? 1 : 0;
    msgs.insert(at, note);

    sxw["messages"] = msgs;

    // 删过消息之后，旧的真实基线不再对应当前条数 —— 清掉，让下一轮退回纯估算；
    // 等下一次请求回来，新的 prompt_tokens 会重新成为基线。
    m_lastPromptTokens = 0;
    m_lastCompletionTokens = 0;
    m_lastSentMsgCount = msgs.size();

    const QString why = cacheExpired
        ? QStringLiteral("（距上次对话约 %1 分钟，已超缓存有效期 %2 分钟，前缀本来就要重算）")
              .arg(qMax<qint64>(1, idleMs / 60000)).arg(cacheTtlMin)
        : QString();
    addTextEvent(MessageType::AI,
                 QStringLiteral("已压缩上下文：清理 %1 条较早的工具调用/超量正文（约 %2k → %3k token）%4；"
                                "完整历史已存为 ai对话.完整历史.json")
                     .arg(dropped).arg(total / 1000).arg(after / 1000).arg(why));
    return true;
}

QString AppWindow::Ai_post(const QString &url, const QString &key,QString &err)
{
    for(int i=0; i<50; ++i) {
        QJsonObject obj;
        for(int i2=0; i2<3; ++i2) {
            //qDebug() << "上下文" << sxw;
            init_system("");//更新系统提示词
            maybeCompressContext();   // 同流式路径：超预算（或缓存过期）先压再发
            m_lastChatMs = QDateTime::currentMSecsSinceEpoch();
            QJsonObject reqObj = sxw;
            applyThinkEffort(reqObj, sxw[QStringLiteral("model")].toString());
            QByteArray response = ai_ui->Ai_post3(url, key, reqObj, 1800000);
            if(response.isEmpty()) {
                err += "接口返回空\n";
                return QString();
            }

            QJsonParseError error;
            QJsonDocument doc = QJsonDocument::fromJson(response, &error);
            if (error.error != QJsonParseError::NoError) {
                err += "接口返回错误json:" + error.errorString()+"\n";
                if(err.contains(key)) err = subTextReplace(err, key, "...");
                return QString();
            }
            obj = doc.object();

            QJsonObject obj2 = obj["error"].toObject();
            QString error_mes = obj2["message"].toString();
            if(error_mes.contains("token")) {
                if (sxw.contains("messages") && sxw["messages"].isArray()) {
                    QJsonArray msgs = sxw["messages"].toArray();
                    if (msgs.size() > 1) {
                        msgs.removeAt(1);
                        sxw["messages"] = msgs;
                    }
                }
                continue;
            }
            if(!error_mes.isEmpty())
            {
                err += error_mes+"\n";
                return QString();
            }
            break;
        }

        QJsonArray arr = obj["choices"].toArray();
        if (arr.isEmpty()) {
            err += "返回的 choices 为空 请确认接口是否正确\n";
            return QString();
        }
        QJsonObject o2 = obj["usage"].toObject();
        int prompt = o2["prompt_tokens"].toInt();
        int completion = o2["completion_tokens"].toInt();
        QJsonObject obj2 = arr.at(0).toObject();
        QJsonObject obj3 = obj2["message"].toObject();
        QString text = obj3["content"].toString();
        const QJsonArray arr2 = obj3["tool_calls"].toArray();
        obj3.remove("reasoning_content");

        if (sxw.contains("messages") && sxw["messages"].isArray()) {
            QJsonArray msgs = sxw["messages"].toArray();
            msgs.append(obj3);
            sxw["messages"] = msgs;
        }
        bool ok = false;
        if (!arr2.isEmpty()) {


            for (const QJsonValue &value : arr2) {
                QJsonObject a = value.toObject();
                QJsonObject function = a["function"].toObject();
                QString tool_name = function["name"].toString();
                QString args = function["arguments"].toString();
                QString callID = a["id"].toString();
                QString data = tools_fun(tool_name,args,sxw["model"].toString());
                if(data.isEmpty())
                {
                    data = "调用函数完成 无返回值...";
                }
                if (!text.isEmpty()) {
                    addMessage(text +"\n调用工具："+tool_name +"\n\n参数："+args+"\n\n返回结果："+data+"\n\n输入:"+QString::number(prompt)+" 补全:"+QString::number(completion),  MessageType::AI);
                    text = QString();
                }else
                    addMessage("调用工具："+tool_name +"\n\n参数："+args+"\n\n返回结果："+data+"\n\n输入:"+QString::number(prompt)+" 补全:"+QString::number(completion),  MessageType::AI);
                if(!data.isEmpty())
                {
                    QJsonArray msgs = sxw["messages"].toArray();

                        QJsonObject toolMsg = climg(data);
                        toolMsg["role"] = "tool";
                        toolMsg["tool_call_id"] = callID;
                        toolMsg["name"] = tool_name;
                        msgs.append(toolMsg);

                    sxw["messages"] = msgs;
                    ok = true;
                }

            }
            if (!text.isEmpty()) {
                addMessage(text,  MessageType::AI);
                text = QString();
            }
            if(qxzd) return QString();
            if (ok) continue;
        }

        return text;
    }
    return QString();
}


// ==================== AppWindow.cpp 实现 ====================

void AppWindow::Ai_posts_stream(const QString &model,std::function<void (const QString &)> callback)
{

    m_stream = std::make_unique<StreamSession>();
    m_stream->model = model;
    // m_err 是「本轮各接口的错误汇总」，只在 tryNextStreamEndpoint 收尾时拼进「所有接口均失败」。
    // 以前从不清 → 上一轮（甚至上几轮）的报错全留在里面，每失败一次就在消息里多叠一行。
    m_err.clear();
    m_stream->callback = callback;
    m_stream->toolHandlers = m_toolHandlers; // 复制全局工具处理器
    updateSendBtn();                        // 进入「中断 / 排队」状态

    // 验证模型
    bool found = false;
    for (const auto &m : std::as_const(ai_ui->modelList)) {
        if (m.name == model) {
            sxw["model"] = m.name;
            found = true;
            break;
        }
    }
    if (!found) {
        if (callback) callback("未找到模型：" + model);
        m_stream.reset();
        updateSendBtn();
        return;
    }


    tryNextStreamEndpoint(m_stream.get());
}

void AppWindow::tryNextStreamEndpoint(StreamSession *s)
{
    if (s->userAborted) {
        if (m_qqFromQq && m_qqAppid > 0 && !qqTargetId().isEmpty())
            qqSendText(QStringLiteral("⏹ 已中断，本轮结束"));
        if (s->callback) s->callback("用户中断");
        finishStreamSession(s, false, false);
        return;
    }

    const ModelData* curModel = nullptr;
    for (const auto &m : std::as_const(ai_ui->modelList)) {
        if (m.name == s->model) {
            curModel = &m;
            break;
        }
    }
    if (!curModel) {
        if (s->callback) s->callback("模型未找到");
        finishStreamSession(s, false);
        return;
    }

    int totalInterfaces = curModel->enabledInterfaceIndices.size();
    if (s->interfaceIndex >= totalInterfaces) {
        QString errMsg = "所有接口均失败";
        if (!m_err.isEmpty()) errMsg += "\n" + m_err;
        if (s->callback) s->callback(errMsg);
        finishStreamSession(s, false);
        return;
    }

    int ifaceIdx = curModel->enabledInterfaceIndices[s->interfaceIndex];
    auto &iface = ai_ui->globalInterfaces[ifaceIdx];
    int keyCount = iface.keys.size();

    if (s->keyIndex >= keyCount) {
        s->interfaceIndex++;
        s->keyIndex = 0;
        tryNextStreamEndpoint(s);
        return;
    }

    s->currentUrl = iface.url;
    s->currentKey = iface.keys[s->keyIndex].key;

    // 创建流式请求
    startStreamRequest(s, s->currentUrl, s->currentKey);
}

void AppWindow::startStreamRequest(StreamSession *s, const QString &url, const QString &key)
{
    // 每次发请求都是一条**全新的流**：上一轮失败重试时留下的半截事件、累到一半的工具参数
    // 必须丢掉。以前没清 —— 重试时同一批 arguments 会往上叠，参数一大，parseSSE 里的
    // 「读对象→改 arguments→写回」就是 O(n²)（Qt5 的 QJsonObject 是 CBOR 容器，写一次
    // 就 resize + memmove 整块），主线程能烧到窗口无响应。2026-12-12 实机栈：
    // memmove ← QByteArray::reallocData ← QJsonObject::setValueAt ← AppWindow::parseSSE。
    s->buffer.clear();
    s->toolCallsMap.clear();
    s->toolArgs.clear();
    s->allReasoning.clear();      // 重试就是趟新流：上一趟的思考别攒进来（QQ 转发用）
    s->dyc = false;
    // 每发一次请求就是一个新的用量轮次：上一趟（含失败重试）的 usage 别带过来
    s->roundPromptTokens = 0;
    s->roundCachedTokens = 0;
    s->roundCompletionTokens = 0;

    // 构建请求体
    QJsonObject obj;
    obj["completion_tokens"] =m_completion_tokens;
    obj["prompt_tokens"] =m_prompt_tokens;
    obj["prompt_tokens_details"] =m_prompt_tokens_details;

    // ⚠ 这里**不能** removeimg()：工具循环里 loadimg 刚把图追加进 messages，
    // 紧接着就要发下一次请求 —— 一剥模型永远看不到图（用户实测「载入了立刻被卸载」）。
    // 图片不再每轮全剥：单次 loadimg 最多 4 张，总量由 removeimg() 的滑动窗口（保留最近 kImgKeep 张）在用户下一轮真正组请求前压回（init_system(text) 里）。
    if (!addmsg.isEmpty()) {
        // 排队那条如果是 QQ 来的，这一串的回复仍然要发回 QQ
        if (m_qqQueued) { m_qqFromQq = true; m_qqQueued = false; }
        // 用户中途插话：只把这句话追加上去。别走 init_system(addmsg) ——
        // 那条路径会 removeimg()，把 AI 刚载入的图顺手剥掉。
        QJsonArray msgs = sxw["messages"].toArray();
        msgs.append(climg(addmsg));
        sxw["messages"] = msgs;
        addMessage2(addmsg, MessageType::User);
    }
    init_system(QString());  // 只刷新系统提示词，不动消息
    maybeCompressContext();  // 超预算（或缓存过期）就压；压完的 messages 才是真正要发出去的那份
    m_lastChatMs = QDateTime::currentMSecsSinceEpoch();   // 这次请求的时间 → 存 last_chat

    // ⚠⚠ 落盘点必须**紧贴**请求：存进文件的 sxw 就是这一刻发出去的 sxw
    // （system 带全文、tools 原样、messages 一条不改）。以前在 append/init_system/压缩之前存，
    // 轮末回调还要把 system 清空、删 tools、removeimg() 剥图才存 → 切会话读回来的上下文
    // 和最后发出的请求对不上，服务端前缀缓存只命中 system+tools（约 8.5k），
    // 剩下几万 token 整段重新计费。现在文件 = 内存 = 最后发出的请求，切回来直接接着用。
    // 文件大点没事（几十 KB~几 MB 而已，用户：3M 都没事）。usage 一起存，打开会话要显示。
    sxw["usage"] = obj;
    saveSessionNow();
    sxw.remove("usage");     // usage 不是请求字段（请求体里不能带）
    addmsg.clear();
    // 记下这次发出去的消息条数：服务端回来的 prompt_tokens 就是「这 N 条 + system + tools」的真实大小，
    // 压缩时用「上一轮真实值 + 这之后新增部分的估算」判断当前体量。
    m_lastSentMsgCount = sxw[QStringLiteral("messages")].toArray().size();
    QJsonObject requestObj = sxw;
    requestObj["stream"] = true;
    applyThinkEffort(requestObj, sxw[QStringLiteral("model")].toString());
    QByteArray jsonData = QJsonDocument(requestObj).toJson(QJsonDocument::Compact);

    QNetworkRequest request;
    request.setUrl(QUrl(url));
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setRawHeader("Authorization", "Bearer " + key.toUtf8());

    QNetworkAccessManager *manager = new QNetworkAccessManager(this);
    s->reply = manager->post(request, jsonData);
    s->reply->ignoreSslErrors();

    connect(s->reply, &QNetworkReply::readyRead, this, &AppWindow::onStreamReadyRead);
    connect(s->reply, &QNetworkReply::finished, this, &AppWindow::onStreamFinished);

    // 初始化 UI 流式显示

}
// 滚动条值变化：用户自己往上翻就暂停自动跟随，滚回底部再恢复
void AppWindow::onScrollChanged(int value)
{
    if (m_programScroll || !m_scroll) return;
    QScrollBar *bar = m_scroll->verticalScrollBar();
    zdgd = (value >= bar->maximum());
}

// 流式开始：正文/思考各起一个块，正文标签挂在 m_liveLabel 上边收边涨。
// 工具调用不在流式阶段画 —— 参数一半一半地冒出来没意义，等执行完直接出一个标签。
void AppWindow::startStreamUI(StreamSession *s, const QString &title)
{
    Q_UNUSED(s);
    if (!m_streamLayout) return;

    // 每个块开头都要清掉攒字缓冲：上一块（尤其是工具参数）没收干净的尾巴
    // 会被当成这一块的开头拼进去，界面上就出现「;}S\","fun":"on_guess"}" 这种残渣。
    liu_text.clear();
    liu_text.reserve(64);

    if (title.contains(QStringLiteral("调用工具"))) {
        m_liveKind = QStringLiteral("tool");
        m_liveLabel = nullptr;
        return;
    }

    if (title.contains(QStringLiteral("思考"))) {
        m_liveKind = QStringLiteral("reason");
        newEventBox(QStringLiteral("思考"));
        if (m_liveLabel)
            m_liveLabel->setStyleSheet(QStringLiteral("color:#9A9384; font-size:12px;"));
        return;
    }

    m_liveKind = QStringLiteral("content");
    newEventBox(QString());          // 正文不要小标题，直接排
}

// 流式灌字：只把增量攒进 pending，由定时器按间隔统一刷一次界面。
// 深度思考动辄几万字，每个 chunk 都 setText 会让 QLabel 整段重排 + 滚动区连锁布局 = 卡死。
void AppWindow::appendLiveChunk(const QString &chunk)
{
    if (!m_liveLabel) return;                 // 没有正在长的块（工具参数流式）就直接丢
    m_livePending += chunk;
    if (!m_liveTimer) return;
    if (m_liveTimer->isActive()) return;      // 已经在等下一次刷新了

    const int total = m_liveText.size() + m_livePending.size();
    int interval = 100;
    if (total > 40000)      interval = 1000;  // 已经很长的思考：一秒一次，别让界面跟着受罪
    else if (total > 20000) interval = 600;
    else if (total > 8000)  interval = 300;
    m_liveTimer->start(interval);
}

void AppWindow::flushLiveChunk()
{
    if (!m_liveLabel) { m_livePending.clear(); return; }

    m_liveText += m_livePending;
    m_livePending.clear();

    // 思考块只画尾部：完整文本留在 m_liveText 里，界面别去排几万字
    static const int kShow = 6000;            // 超过这个长度就开始折叠
    static const int kTail = 2500;            // 折叠后保留的尾部长度
    QString shown = m_liveText;
    if (m_liveKind == QLatin1String("reason") && shown.size() > kShow) {
        const int cut = shown.size() - kTail;
        shown = QStringLiteral("…（前面 %1 字已折叠）\n").arg(cut) + shown.right(kTail);
    }

    m_liveLabel->setText(shown);
    if (zdgd) scrollToBottom();
}

void AppWindow::appendReasoningChunk(StreamSession *s, const QString &chunk)
{
    Q_UNUSED(s);
    appendLiveChunk(chunk);
}

void AppWindow::appendContentChunk(StreamSession *s, const QString &chunk)
{
    Q_UNUSED(s);
    appendLiveChunk(chunk);
}

void AppWindow::appendToolCallChunk(StreamSession *s, const QString &info)
{
    Q_UNUSED(s);
    Q_UNUSED(info);
    // 工具参数边生成边显示只会刷屏，这里故意留空
}

// 思考收尾：不再把几万字灰字摊在页面上，收成一行「▶ 思考过程 · N 字」。
// 完整文本只留在内存里，点开时才灌进一个限高只读框 —— 一次性排进 QLabel 会把界面钉住。
void AppWindow::collapseReasonBlock(QLabel *body, const QString &full)
{
    QWidget *box = body ? body->parentWidget() : nullptr;
    if (!box) return;
    QVBoxLayout *v = qobject_cast<QVBoxLayout *>(box->layout());
    if (!v) return;

    body->setText(QString());          // 流式阶段那截尾巴不要了，完整文本在 full 里
    body->hide();

    QPushButton *head = new QPushButton(box);
    head->setCursor(Qt::PointingHandCursor);
    head->setFocusPolicy(Qt::NoFocus);
    head->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    head->setStyleSheet(QStringLiteral(
        "QPushButton { background:#FAF4E9; color:#8C7857; border:1px solid #EADFC9;"
        "              border-radius:6px; padding:4px 10px; font-size:12px; text-align:left; }"
        "QPushButton:hover { background:#F5EBDC; }"));

    const QString fmt = QStringLiteral("%1  思考过程 · %2 字（点开）");
    head->setText(fmt.arg(QStringLiteral("▶"), QString::number(full.size())));

    // 原来的「思考」小标题让位（hide 掉就行，隐藏的控件不占布局空间）
    if (v->count() > 0) {
        QWidget *old = v->itemAt(0)->widget();
        if (old && old != body) old->hide();
    }
    v->insertWidget(0, head);

    QPlainTextEdit *viewer = nullptr;
    bool expanded = false;
    connect(head, &QPushButton::clicked, box,
            [this, box, v, head, full, fmt, viewer, expanded]() mutable {
        if (!viewer) {
            viewer = new QPlainTextEdit(box);
            viewer->setReadOnly(true);
            viewer->setMaximumHeight(300);
            viewer->setPlainText(full);
            QFont f(QStringLiteral("Consolas"));
            f.setStyleHint(QFont::Monospace);
            f.setPointSize(9);
            viewer->setFont(f);
            viewer->setStyleSheet(QStringLiteral(
                "background:#FCFAF6; color:#6F6757; border:1px solid #EFE6D8;"
                "border-radius:6px; font-size:12px;"));
            v->insertWidget(1, viewer);
        }
        expanded = !expanded;
        viewer->setVisible(expanded);
        head->setText(fmt.arg(expanded ? QStringLiteral("▼") : QStringLiteral("▶"),
                              QString::number(full.size())));
        if (zdgd) scrollToBottom();
    });
}

// 流式收尾：把正在增长的纯文本块转成富文本（markdown 加粗/行内代码一次算完）
void AppWindow::finalizeLiveBlock()
{
    if (m_liveTimer) m_liveTimer->stop();
    if (!m_livePending.isEmpty() && m_liveLabel) {
        m_liveText += m_livePending;
    }
    m_livePending.clear();

    if (!m_liveLabel) { m_liveText.clear(); return; }

    const QString txt = m_liveText;
    const QString kind = m_liveKind;
    m_liveText.clear();

    // 思考：整段收起来，只留一行标题条
    if (kind == QLatin1String("reason")) {
        QLabel *body = m_liveLabel;
        QWidget *box = body->parentWidget();
        if (txt.trimmed().isEmpty()) {
            if (box) box->deleteLater();      // 一句没想出来就别留个空壳
        } else {
            collapseReasonBlock(body, txt);
        }
        m_liveLabel = nullptr;
        m_liveKind.clear();
        return;
    }

    if (!txt.trimmed().isEmpty()) {
        m_liveLabel->setTextFormat(Qt::RichText);
        m_liveLabel->setText(mdToHtml(txt));
    }
    m_liveLabel = nullptr;
    m_liveKind.clear();
}

void AppWindow::onStreamReadyRead()
{
    if (!m_stream || !m_stream->reply) return;

    QByteArray data = m_stream->reply->readAll();
    m_stream->buffer.append(data);

    // 先检查是否有 JSON 错误（非 data: 开头的错误响应）
    QJsonParseError jsonErr;
    QJsonDocument doc = QJsonDocument::fromJson(data, &jsonErr);
    if (jsonErr.error == QJsonParseError::NoError) {
        QJsonObject obj = doc.object();
        if (obj.contains("error")) {
            QJsonObject errObj = obj["error"].toObject();
            QString errText = errObj["message"].toString();
            if (!errText.isEmpty()) {
                const QString raw = errObj["metadata"].toObject()["raw"].toString();
                if (!raw.isEmpty() && raw != errText) errText += "\n" + raw;
                m_err += (m_err.isEmpty() ? QString() : QStringLiteral("\n")) + errText;
            }
            return;
        }
    }

    // 按 SSE 规范拆分事件 (以 \n\n 分隔)
    int idx;
    while ((idx = m_stream->buffer.indexOf("\n\n")) != -1) {
        QByteArray event = m_stream->buffer.left(idx);
        m_stream->buffer.remove(0, idx + 2);
        parseSSE(m_stream.get(), event.trimmed());
    }
}

void AppWindow::parseSSE(StreamSession *s, const QByteArray &line)
{
    if (!line.startsWith("data: ")) return;
    QByteArray data = line.mid(6);
    if (data == "[DONE]") return; // 某些 API 用 [DONE] 结束，但我们依靠 finish_reason
    m_ok = true;
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(data, &err);
    if (err.error != QJsonParseError::NoError) return;

    QJsonObject obj = doc.object();
    QJsonObject usage = obj["usage"].toObject();
    if(usage.contains("completion_tokens")){

        int completion_tokens =usage["completion_tokens"].toInt();
        int prompt_tokens =usage["prompt_tokens"].toInt();
        // prompt_tokens_details 是个**对象**（{"cached_tokens": N}），直接 toInt() 永远是 0 ——
        // 这就是「明明命中了缓存却显示 0」的原因。各家字段名还不一样，挨个兜一下。
        int prompt_tokens_details = 0;
        const QJsonObject ptd = usage.value(QStringLiteral("prompt_tokens_details")).toObject();
        const QJsonObject itd = usage.value(QStringLiteral("input_tokens_details")).toObject();  // 少数中转套了这层壳
        prompt_tokens_details = ptd.value(QStringLiteral("cached_tokens")).toInt();
        if (prompt_tokens_details == 0)
            prompt_tokens_details = ptd.value(QStringLiteral("cache_read_input_tokens")).toInt();
        if (prompt_tokens_details == 0)
            prompt_tokens_details = itd.value(QStringLiteral("cached_tokens")).toInt();
        if (prompt_tokens_details == 0)   // DeepSeek 官方放在顶层
            prompt_tokens_details = usage.value(QStringLiteral("prompt_cache_hit_tokens")).toInt();
        if (prompt_tokens_details == 0)   // 有些中转直接给顶层 cached_tokens
            prompt_tokens_details = usage.value(QStringLiteral("cached_tokens")).toInt();
        if (prompt_tokens_details == 0)
            prompt_tokens_details = usage.value(QStringLiteral("cache_read_input_tokens")).toInt();
        if (prompt_tokens_details == 0)   // Gemini 口径
            prompt_tokens_details = usage.value(QStringLiteral("cachedContentTokenCount")).toInt();
        // 原样留一份：状态条 tooltip 显示它 —— 一直显示 0 时，看一眼接口到底给了哪些字段
        m_lastUsageRaw = QString::fromUtf8(QJsonDocument(usage).toJson(QJsonDocument::Compact));

        // 单次值（不累加）：上下文预算拿这个当真实基线，比字符估算靠谱得多。
        // 注意 prompt_tokens 含 system + 全部 messages + tools，正是"这次发出去的上下文有多大"。
        m_lastPromptTokens = prompt_tokens;
        m_lastCompletionTokens = completion_tokens;
        // 这一轮（单次 HTTP 请求）的用量 → 本轮结束时挂「消耗-缓存」标签
        s->roundPromptTokens = prompt_tokens;
        s->roundCachedTokens = prompt_tokens_details;
        s->roundCompletionTokens = completion_tokens;

        m_completion_tokens +=completion_tokens;
        m_prompt_tokens +=prompt_tokens;
        m_prompt_tokens_details +=prompt_tokens_details;

        m_completion_tokens2 +=completion_tokens;
        m_prompt_tokens2 +=prompt_tokens;
        m_prompt_tokens_details2 +=prompt_tokens_details;


        m_completion_tokens3 +=completion_tokens;
        m_prompt_tokens3 +=prompt_tokens;
        m_prompt_tokens_details3 +=prompt_tokens_details;


    }
    QJsonArray choices = obj["choices"].toArray();
    if (choices.isEmpty()) return;
    QJsonObject choice = choices[0].toObject();
    QJsonObject delta = choice["delta"].toObject();

    if (delta.contains("reasoning_content")) {
        QString chunk = delta["reasoning_content"].toString();
        if (!chunk.isEmpty()) {

            if(s->accumulatedReasoning.isEmpty()){
                startStreamUI(s,"💬 思考:");
                s->accumulatedReasoning.reserve(64*1024);//预分配 64k
                liu_text.reserve(64);
            }
            s->accumulatedReasoning.append(chunk);
            // QQ 转发要的是「整轮思考原文」：accumulatedReasoning 一会儿就被清掉了，
            // 这里单独攒一份（增量块直接首尾相接，别插换行）
            if (s->allReasoning.size() < 200 * 1024) s->allReasoning += chunk;
            liu_text.append(chunk);
            if(liu_text.size()>40){
                appendReasoningChunk(s, liu_text);
                liu_text.clear();
                liu_text.reserve(64);
            }
        }
    }

    // 处理正文内容
    QString chunk = delta["content"].toString();
    if (!chunk.isEmpty()) {

        if(s->accumulatedContent.isEmpty())
        {
            s->accumulatedContent.reserve(64*1024);
            liu_text.clear();
            liu_text.reserve(64);
            if(!s->accumulatedReasoning.isEmpty())
            {
                finalizeLiveBlock();          // 思考块就地收尾，不再「删掉重画」
                s->accumulatedReasoning.clear();
            }
            startStreamUI(s,"📝 正文:");
        }
        s->accumulatedContent.append(chunk) ;
        liu_text.append(chunk);
        if(liu_text.size()>40){
            appendContentChunk(s, liu_text);
            liu_text.clear();
            liu_text.reserve(64);
        }

    }

    // 处理工具调用
    if (delta.contains("tool_calls")) {
        // 参数超过这个量级就不是正常工具调用了，收下去只会把内存吃穿
        static const int kMaxToolArgs = 6 * 1024 * 1024;
        QJsonArray calls = delta["tool_calls"].toArray();
        for (const QJsonValue &v : std::as_const(calls)) {
            QJsonObject call = v.toObject();
            int index = call["index"].toInt();
            QJsonObject newFunc = call["function"].toObject();
            const QString newArgs = newFunc["arguments"].toString();

            if (!s->toolCallsMap.contains(index)) {

                // 只存「壳」：arguments 单独按字符串攒（见 toolArgs 的注释）。
                // 对象里那个 arguments 会一直是空的，所以后面任何写值都是 O(1)。
                QJsonObject shell = call;
                QJsonObject shFn = shell["function"].toObject();
                s->toolArgs[index] = shFn["arguments"].toString();
                shFn["arguments"] = QString();
                shell["function"] = shFn;
                s->toolCallsMap[index] = shell;

                if(!s->dyc){
                    s->dyc =true;
                    liu_text.clear();
                    liu_text.reserve(64);
                    if(!s->accumulatedReasoning.isEmpty()){
                        finalizeLiveBlock();
                        s->accumulatedReasoning.clear();
                    }
                    if(!s->accumulatedContent.isEmpty()){
                        finalizeLiveBlock();
                    }
                    startStreamUI(s,"🔧 调用工具("+newFunc["name"].toString()+")");
                }

            } else {
                // ⚠ 这里曾经是「取出整个 QJsonObject → 拼 arguments → 写回去」，
                // 每来一个增量就 memmove 一遍整块（Qt5 的 QJsonObject 底层是 CBOR 容器）。
                // 参数一大就是 O(n²)，实机抓到主线程在 memmove 里烧了 4 分钟、窗口无响应。
                // 现在参数只往字符串里追加（摊销 O(1)），最后收尾时再合成一次对象。
                QString &acc = s->toolArgs[index];
                if (!newArgs.isEmpty() && acc.size() < kMaxToolArgs) {
                    // 有的中转每块都甩**完整**参数而不是增量：整体替换，不然会一直叠加
                    if (newArgs.size() > acc.size() && newArgs.startsWith(acc)) acc = newArgs;
                    else acc += newArgs;
                    if (acc.size() > kMaxToolArgs) acc.truncate(kMaxToolArgs);
                }

                // 工具参数本来就不边生成边显示（appendToolCallChunk 是空实现），
                // 收下就丢；关键是**每次都要清掉**，别把残渣留到下一块思考里去
                appendToolCallChunk(s, newArgs);
                liu_text.clear();
                liu_text.reserve(64);

                QJsonObject existing = s->toolCallsMap[index];
                QJsonObject exFn = existing["function"].toObject();
                const QString newName = newFunc["name"].toString();
                if (!newName.isEmpty() && exFn["name"].toString() != newName)
                    exFn["name"] = newName;
                existing["function"] = exFn;
                const QString newId = call["id"].toString();
                if (!newId.isEmpty() && existing["id"].toString() != newId)
                    existing["id"] = newId;
                s->toolCallsMap[index] = existing;
            }
            // 实时显示工具调用名称（只显示一次）
            static QSet<int> shownToolIndices; // 可以放到会话里
            if (!shownToolIndices.contains(index)) {
                QString toolName = call["function"].toObject()["name"].toString();
                if (!toolName.isEmpty()) {
                    shownToolIndices.insert(index);
                }
            }
        }
    }
    /*
    // 检查是否结束
    QString finish = choice["finish_reason"].toString();
    if (finish == "stop" || finish == "tool_calls") {

        QJsonObject assistantMsg;
        assistantMsg["role"] = "assistant";
        assistantMsg["content"] = s->accumulatedContent;

        if (!s->toolCallsMap.isEmpty()) {
            QJsonArray toolCallsArray;
            QList<int> keys = s->toolCallsMap.keys();
            std::sort(keys.begin(), keys.end());
            for (int idx : std::as_const(keys)) {
                toolCallsArray.append(s->toolCallsMap[idx]);
            }
            assistantMsg["tool_calls"] = toolCallsArray;
        }
        QJsonArray msgs = sxw["messages"].toArray();
        msgs.append(assistantMsg);
        sxw["messages"] = msgs;
        s->toolCallPending = (finish == "tool_calls");
        s->finished = true;

        if(!s->accumulatedContent.isEmpty()){
            QTextCursor c(chatTextEdit->document());
            c.setPosition(s->aiReplyStartPos);
            c.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
            c.removeSelectedText();
            addMessage2(s->accumulatedContent,MessageType::AI);
        }
    }
*/
}

void AppWindow::onStreamFinished()
{
    if (!m_stream) return;
    auto *s = m_stream.get();
    if (!s->reply) return;

    bool success = (s->reply->error() == QNetworkReply::NoError);
    QString error = success ? QString() : s->reply->errorString();

    // 处理剩余 buffer
    if (!s->buffer.isEmpty()) {
        parseSSE(s, s->buffer);
        s->buffer.clear();
    }

    s->reply->deleteLater();
    s->reply = nullptr;
    QJsonObject assistantMsg;
    assistantMsg["role"] = "assistant";
    assistantMsg["content"] = s->accumulatedContent;
    QJsonArray toolCallsArray;
    if (!s->toolCallsMap.isEmpty()) {

        QList<int> keys = s->toolCallsMap.keys();
        std::sort(keys.begin(), keys.end());
        for (int idx : std::as_const(keys)) {
            // 参数在 toolArgs 里单独攒，这里一次性合回对象 —— 全程只做这一次拷贝
            QJsonObject call = s->toolCallsMap[idx];
            QJsonObject fn = call["function"].toObject();
            fn["arguments"] = s->toolArgs.value(idx);
            call["function"] = fn;
            toolCallsArray.append(call);
        }
        assistantMsg["tool_calls"] = toolCallsArray;
    }
    QJsonArray msgs = sxw["messages"].toArray();
    msgs.append(assistantMsg);
    sxw["messages"] = msgs;

    // 这一轮回复已经落地 → 立刻存一次。任务能跑几十分钟，中途崩了 / 直接关窗，
    // 至少已完成的每一轮都在盘上（只剩「当前正在生成的那段」会丢，那段存在 _streaming 里）。
    saveSessionNow();


    // 正文收尾：流式块转富文本，token 统计挪到底部状态条
    // 先把不足 40 字、还没刷出去的尾巴补上，不然最后半句会被丢掉
    if (!liu_text.isEmpty()) {
        if (m_liveKind == QLatin1String("content"))     appendContentChunk(s, liu_text);
        else if (m_liveKind == QLatin1String("reason")) appendReasoningChunk(s, liu_text);
        liu_text.clear();
    }
    finalizeLiveBlock();
    updateTokenStatus();   // 底部「输入/补全/缓存」常显，跑完一轮刷成最新累计
    m_prompt_tokens3 = 0;
    m_completion_tokens3 = 0;
    m_prompt_tokens_details3 = 0;

    if (s->userAborted) {

        // 中断时已有的正文在上面（函数开头）已经无条件 append 进 messages 了，这里不能再加一条：
        // 以前这块又拼了一遍同样的 assistantMsg（而且 tool_calls 给的是空数组），
        // 结果是每中断一次上下文里就多一份重复回复。现在只补回调就走。
        if (m_qqFromQq) qqSendText(QStringLiteral("⏹ 已中断，本轮结束（正文里已有的部分就是当前进度）"));
        if (s->callback) s->callback("用户中断");
        finishStreamSession(s, false, false);      // 上面已经说了「本轮结束」，别再补一条
        return;
    }

    // 错误处理与重试逻辑
    if (!success) {
        // 「上下文超限」的报错各网关说法不同：英文常见 maximum context length / too many tokens /
        // exceeds the limit，中文常见「超出上下文长度」「内容过长」。以前只认 "token"，
        // 中文网关一旦超限就会被误判成密钥问题，去换接口白试一圈。
        const bool ctxLimit = error.contains(QLatin1String("token"), Qt::CaseInsensitive)
            || error.contains(QLatin1String("context"), Qt::CaseInsensitive)
            || error.contains(QLatin1String("maximum"), Qt::CaseInsensitive)
            || error.contains(QLatin1String("too long"), Qt::CaseInsensitive)
            || error.contains(QLatin1String("exceed"), Qt::CaseInsensitive)
            || error.contains(QStringLiteral("上下文"))
            || error.contains(QStringLiteral("超出"))
            || error.contains(QStringLiteral("过长"));
        if (ctxLimit && s->retryCount < 3) {
            s->retryCount++;
            // 先按预算压一次（发请求前的估算可能低估了，服务端才是最终裁判）；
            // 压下去了就别再删最后一条 —— 那是刚生成的回复，删了等于白跑一遍。
            // 先按「当前体量的一半」强制压一次。不能只按配置阈值压：
            // 配置写 300k 而网关真实窗口只有 128k 时，按 300k 判断根本不会动手，
            // 于是只能反复删最后一条，白跑三次。
            const QJsonArray cmpMsgs = sxw[QStringLiteral("messages")].toArray();
            const qint64 est = estContextTokens(cmpMsgs, buildSystemPrompt());
            const bool zipOk = maybeCompressContext(
                static_cast<int>(qBound<qint64>(20000, est / 2, 200000)));
            if (!zipOk) {
                // 压不下去（历史已经很少，或者全是保护区）= 最后一条多半是无效回复，回退它
                QJsonArray msgs = sxw["messages"].toArray();
                if (msgs.size() > 1) {
                    msgs.removeLast();
                    sxw["messages"] = msgs;
                }
            }
            startStreamRequest(s, s->currentUrl, s->currentKey);
            return;
        }

        // 图片兜底：图床 URL 网关拉不到（防盗链 403 / 不认远程 url / 链接过期）时，
        // 整轮请求会直接失败。这时把上下文里的图全剥掉、同一接口重发一次，降级成纯文本 ——
        // 总比让整轮对话死在一张图上强。只做一次，剥完再失败就走正常的换接口流程。
        if (!s->imgStripped && countImagesInContext(sxw["messages"].toArray()) > 0) {
            s->imgStripped = true;
            // 必须让用户看见：否则他只会觉得「图莫名其妙没了」。
            // （base64 兜底已取消 —— 图片一律走图床，网关拉不到链接就只能剥图重试）
            addTextEvent(MessageType::AI,
                         QStringLiteral("（接口没能取到上下文里的图片，已把图片移出本轮上下文后重试一次。"
                                        "如果经常这样，说明该网关不认当前图床的链接，可换一个图床地址 ai_img_cdn_url）"));
            removeimg(true);
            // 上面已经把这个失败的 assistant（空正文）追加进 messages 了，重发前回退掉
            QJsonArray rmsgs = sxw["messages"].toArray();
            if (!rmsgs.isEmpty()) {
                rmsgs.removeLast();
                sxw["messages"] = rmsgs;
            }
            startStreamRequest(s, s->currentUrl, s->currentKey);
            return;
        }

        // 切换密钥或接口
        s->retryCount = 0;
        const ModelData* curModel = nullptr;
        for (const auto &m : std::as_const(ai_ui->modelList)) {
            if (m.name == s->model) {
                curModel = &m;
                break;
            }
        }
        if (curModel) {
            int ifaceIdx = curModel->enabledInterfaceIndices[s->interfaceIndex];
            auto &iface = ai_ui->globalInterfaces[ifaceIdx];
            int keyCount = iface.keys.size();
            if (s->keyIndex + 1 < keyCount) {
                s->keyIndex++;
            } else {
                s->interfaceIndex++;
                s->keyIndex = 0;
            }
            tryNextStreamEndpoint(s);
            return;
        }
        if (m_qqFromQq) qqSendText(QStringLiteral("❌ 出错：") + error);
        if (s->callback) s->callback(error);
        finishStreamSession(s, false);
        return;
    }

    // 成功：如果还有工具调用待处理，执行工具并继续
    if (toolCallsArray.size()!=0) {
        s->toolCallPending = false;

        // QQ：**先把这一轮的思考和正文发出去，再跑工具**。
        // 画图/跑命令动辄几十秒，原来等工具跑完才 flush —— 手机上就是「一片静默，画完了
        // 才冒出一大段思考 + 那句『我先画个图』」，顺序全反了。工具摘要留到跑完再发（要带 diff）。
        if (m_qqFromQq) qqFlushSay(s->allReasoning, s->accumulatedContent);
        s->allReasoning.clear();
        s->accumulatedReasoning.clear();
        s->accumulatedContent.clear();

        QJsonArray msgs = sxw["messages"].toArray();
        if (!msgs.isEmpty()) {
            QJsonObject last = msgs.last().toObject();

            if (last["role"].toString() == "assistant" && last.contains("tool_calls")) {
                const QJsonArray toolCalls = last["tool_calls"].toArray();
                QJsonArray pendingImgParts;          // loadimg 攒下来的图，最后统一追加
                QStringList allLoaded;               // 这批图的「文件名 宽x高」，写进占位文字
                // 单次 loadimg 最多 4 张。上下文里的图片总量由 removeimg() 的滑动窗口在轮末压回，
                // 所以这里不能再按「总量 8 张」卡死 —— 那样一旦长了图，AI 之后永远载不进新图。
                const int imgBudget = 4;
                for (const QJsonValue &v : toolCalls) {
                    QJsonObject call = v.toObject();
                    QString id = call["id"].toString();
                    QJsonObject func = call["function"].toObject();
                    QString name = func["name"].toString();
                    QString args = func["arguments"].toString();

                    // 查找注册的工具处理器，否则调用默认 tools_fun
                    QString result;
                    if (s->toolHandlers.contains(name)) {
                        result = s->toolHandlers[name](name, args);
                    } else {
                        result = tools_fun(name, args, sxw["model"].toString());
                    }
                    if (result.isEmpty()) result = "工具调用完成，无返回值";

                    // loadimg：图片本体不能塞进 tool 消息（content 只能是字符串），
                    // 先攒在 pendingImgParts 里，等所有 tool 消息都追加完再统一作为一条
                    // user 消息追加 —— 别破坏 assistant(tool_calls) 后面紧跟 tool 的顺序
                    if (name == QLatin1String("loadimg")) {
                        QStringList loaded;
                        // p2 = 清晰度。low 压到 512（OpenAI 的 low 档，token 固定 ~85），
                        // 适合「先看看有没有 / 版式长什么样」；high 1280，读报错文字、比对像素。
                        const QJsonObject la = QJsonDocument::fromJson(args.toUtf8()).object();
                        QString det = la.value(QStringLiteral("p2")).toString().trimmed().toLower();
                        if (det != QLatin1String("low") && det != QLatin1String("high"))
                            det = QStringLiteral("auto");

                        const QStringList paths = imgPathsFromArg(args, m_dir);
                        QStringList failedCdn;
                        for (const QString &p : paths) {
                            if (pendingImgParts.size() >= imgBudget) break;   // 单次最多 4 张
                            QString info;
                            bool usedCdn = false;
                            const QString uri = imgToRefUri(p, &info, &usedCdn, det);
                            if (uri.isEmpty()) {
                                // 已取消 base64 兜底：图床上传失败就不进上下文，别静默当「没这张图」
                                failedCdn.append(QFileInfo(p).fileName());
                                continue;
                            }
                            QJsonObject part;
                            part["type"] = QStringLiteral("image_url");
                            QJsonObject u;
                            u["url"] = uri;
                            // auto 不写 detail：不认这个字段的网关最安全；low/high 才显式要求
                            if (det != QLatin1String("auto")) u["detail"] = det;
                            part["image_url"] = u;
                            pendingImgParts.append(part);
                            loaded.append(info
                                          + (det == QLatin1String("low") ? QStringLiteral(" low") : QString())
                                          + (usedCdn ? QStringLiteral("（图床）") : QString()));
                            allLoaded.append(info);
                        }
                        if (loaded.isEmpty()) {
                            if (!failedCdn.isEmpty())
                                result = QStringLiteral("图床上传失败，这些图片没有放进上下文：")
                                         + failedCdn.join(QStringLiteral("，"))
                                         + QStringLiteral("（已不再用 base64 兜底；检查图床/网络后再 loadimg）");
                            else
                                result = pendingImgParts.size() >= imgBudget
                                    ? QStringLiteral("这批已经载满 4 张了，剩下的图下一轮再看；先基于已载入的图回答。")
                                    : QStringLiteral("没读到图片：路径不存在，或不是能解码的图片。p1 用 ![img](本地路径) 或直接写路径。");
                        } else {
                            // 「看不到图 = 已卸载」的约定在生成时就写定，之后卸载时一个字都不改。
                            result = QStringLiteral("已把 %1 张图片载入上下文：%2。直接看图上的内容回答，不要再猜。"
                                                     "（图会保留最近的一批，更早的会被移出上下文；以后回头如果看不到图，"
                                                     "就说明已被移出，需要再看请重新 loadimg）")
                                         .arg(loaded.size()).arg(loaded.join(QStringLiteral("，")));
                        }
                    }

                    // 进上下文的那份要截断（防单次工具把整轮上下文塞满）；
                    // 标签上留的也限一下，别让 tooltip / 弹窗被几 MB 文本拖住
                    const QString ctxResult = clampToolResult(result);

                    // 一次调用 = 一个标签；参数、返回、改了哪几行都塞进标签里
                    addToolChip(name, args, clampToolResult(result, 20000));

                    QJsonObject toolMsg;
                    toolMsg["role"] = "tool";
                    toolMsg["content"] = ctxResult;
                    toolMsg["tool_call_id"] = id;
                    toolMsg["name"] = name;
                    msgs.append(toolMsg);
                }
                if (!pendingImgParts.isEmpty()) {
                    QJsonArray content;
                    QJsonObject tpart;
                    tpart["type"] = QStringLiteral("text");
                    // 这句在**生成时**就写定，之后卸载图片时一个字都不改（改了就破坏 prompt 前缀缓存）。
                    // 所以把「没有图 = 已卸载」的约定直接写进这句里，模型自己就能判断。
                    tpart["text"] = allLoaded.isEmpty()
                        ? QStringLiteral("（以下是 loadimg 载入的图片；若这里看不到图，说明已从上下文卸载，要再看请重新 loadimg）")
                        : QStringLiteral("（以下是 loadimg 载入的图片：%1；若这里看不到图，说明已从上下文卸载，要再看请重新 loadimg）")
                              .arg(allLoaded.join(QStringLiteral("、")));
                    content.append(tpart);
                    for (const QJsonValue &pv : std::as_const(pendingImgParts))
                        content.append(pv);
                    QJsonObject imgMsg;
                    imgMsg["role"] = "user";
                    imgMsg["content"] = content;
                    msgs.append(imgMsg);
                }
                sxw["messages"] = msgs;
            }
        }
        // 继续请求，将工具结果送回模型
        // （QQ 发起的任务：工具跑完了，🔧 摘要 + 画好的图现在发；思考/正文前面已经发过）
        if (m_qqFromQq) qqFlushTools();
        s->allReasoning.clear();
        s->accumulatedReasoning.clear();
        s->accumulatedContent.clear();
        s->toolCallsMap.clear();
        s->toolArgs.clear();
        // 这一轮请求的用量标签（跟在工具 chip 后面）；下一轮发出去前先记着
        addUsageChip(s->roundPromptTokens, s->roundCachedTokens, s->roundCompletionTokens);
        startStreamRequest(s, s->currentUrl, s->currentKey);
        return;
    }
    if(!addmsg.isEmpty())
    {
        if (m_qqFromQq) qqFlushTurn(s->allReasoning, s->accumulatedContent);
        m_chipRow = nullptr;                  // 这一轮没有工具 chip，另起一行挂用量标签
        m_chipFlow = nullptr;
        addUsageChip(s->roundPromptTokens, s->roundCachedTokens, s->roundCompletionTokens);
        s->allReasoning.clear();
        s->accumulatedReasoning.clear();
        s->accumulatedContent.clear();
        s->toolCallsMap.clear();
        s->toolArgs.clear();
        startStreamRequest(s, s->currentUrl, s->currentKey);
        return;
    }
    if (m_qqFromQq) qqFlushTurn(s->allReasoning, s->accumulatedContent);
    m_chipRow = nullptr;                      // 收尾轮：标签挂在正文下面，别塞回上面那行
    m_chipFlow = nullptr;
    addUsageChip(s->roundPromptTokens, s->roundCachedTokens, s->roundCompletionTokens);
    if (s->callback) s->callback(QString());
    finishStreamSession(s, true);
}

void AppWindow::finishStreamSession(StreamSession *s, bool success, bool qqEndNote)
{
    Q_UNUSED(success);
    // QQ 发起的这轮彻底收尾 → 给手机补一条「已结束」，不然跑完了/中断了手机那头毫无反馈。
    // 必须在清 m_qqFromQq 之前判断；sendType / target 还在，qqSendText 入队时就快照目标。
    const bool notifyQq = qqEndNote && m_qqFromQq && m_qqAppid > 0 && !qqTargetId().isEmpty();
    // 这一串请求彻底结束：QQ 标记复位（工具轮之间不会走到这里，那里是 startStreamRequest 接着跑）
    m_qqFromQq = false;
    m_qqQueued = false;
    updateTokenStatus();      // 正常结束、中断、出错都刷一遍，数字不会停在上一轮
    m_stream.reset();
    updateSendBtn();          // 按钮回到「发送」（中断后也不会卡在「中断」）
    if (notifyQq) qqSendText("🏁 本轮已结束\n>"+m_statusLabel->text());

    // 每轮结束给插件目录留一版（内容没变自动跳过）。
    // 用 singleShot 挪到这一拍之后再扫目录：此刻可能还在回调里，别把收尾拖慢。
    if (success && !m_dir.isEmpty())
        QTimer::singleShot(0, this, [this]() {
            if (m_dir.isEmpty() || m_stream) return;
            makeBackup(m_sessionTitle.isEmpty()
                           ? QStringLiteral("对话结束自动备份")
                           : QStringLiteral("自动 · %1").arg(m_sessionTitle.left(30)),
                       true);
        });
}
void AppWindow::onSendMessage_stream(const QString &text)
{

    if (m_dir.isEmpty()) {
        QMessageBox::warning(this, "", "请先打开一个文件夹，因为本 AI 对话会涉及操作文件");
        return;
    }
    zdgd = true;
    sendBtn->setText("中断");

    if (!sxw.contains("messages") || !sxw["messages"].isArray()) {
        QJsonArray msgs;
        if (!g_system.isEmpty()) {
            QJsonObject systemMsg;
            systemMsg["role"] = "system";
            systemMsg["content"] = buildSystemPrompt();
            msgs.append(systemMsg);
        }
        QJsonObject userMsg = climg(text);      // 走 climg：带图（QQ 发来的 / 粘贴的）才会变成 image_url
        msgs.append(userMsg);
        sxw["messages"] = msgs;
        addMessage2(text, MessageType::User);
    } else {
        init_system(text);
    }

    // 别在这里做 trimToolResponses / trimContextByMessageCount（详见 onSendMessage 里的说明）：
    // 它们会把较早的工具返回截成 64 字符、并整条删掉最老的消息（含带图的），
    // 表现就是「图床的图也被卸载」。上下文大小统一交给 maybeCompressContext() 按 token 预算处理。
    QString model = modelCombo->currentText();
    sxw["model"] = model;
    sxw["tools"] = m_fun;
    sxw.remove("usage");
    m_completion_tokens2 =0;
    m_prompt_tokens2 =0;
    m_prompt_tokens_details2 =0;
    m_completion_tokens3 =0;
    m_prompt_tokens3 =0;
    m_prompt_tokens_details3 =0;

    m_ok = false;
    Ai_posts_stream(model, [this](const QString &err) {
        if(!m_ok)
        {
            addMessage2("错误：所有接口都未返回数据" , MessageType::AI);
        }
        // ⚠ 这里以前会把 system.content 清成 ""、删掉 tools、再 removeimg() 才落盘 ——
        //   等于把「刚刚发出去的那份上下文」改了再存文件：切会话读回来和上次请求对不上，
        //   前缀缓存只命中 system+tools（约 8.5k），剩下几万 token 全部重新计费。
        //   现在**原样存 sxw**：system 全文、tools、messages 一条不改，和最后发出的请求逐字节一致。
        //   （剥图只在用户下一轮真正组请求前由 init_system(text) → removeimg() 做。）
        if (!err.isEmpty()) {
            addTextEvent(MessageType::AI, QStringLiteral("错误：") + err);
        }
        QJsonObject obj;
        obj["completion_tokens"] =m_completion_tokens;
        obj["prompt_tokens"] =m_prompt_tokens;
        obj["prompt_tokens_details"] =m_prompt_tokens_details;
        sxw["usage"]=obj;
        saveSession();
        updateSendBtn();
    });
}