#include <QJsonObject>
#include "aiwidget.h"
#include <QJsonDocument>
#include <QJsonArray>
#include "bqbgl.h"
#include "global.h"
#include "ailog.h"   // AI 长期日志（write_log 的后端）
#include <QTextDocumentFragment>

#include "netmanager.h"
#include <memory>
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>
#include <QDebug>

extern bqbgl *ai_bqbgl;

// 异步状态机的「下一步」句柄。
// lambda 想递归调用自己，正常做法是先捕获持有它的 shared_ptr；但嵌套 lambda 不能跳过
// 中间那层去捕获更外层的局部变量（就是刚才那个编译错误）。所以改成把自身当参数传进去。
// 附带好处：fn 不持有指向自己的引用 → 不会循环引用泄漏。
struct AsyncStep;
using AsyncStepPtr = std::shared_ptr<AsyncStep>;
struct AsyncStep {
    std::function<void(const AsyncStepPtr &self, int a, int b)> fn;
};
QString _tools(const QString &code,const QString &args,const MessageEvent &ev,const QString &mode)
{
    Ai_Fun aifun;
    QJsonParseError error;
    QJsonDocument doc = QJsonDocument::fromJson(args.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError) {

        return "调用函数时 参数错误\n";
    }
    QJsonObject obj=doc.object();

    //{"p2":"苹果","p1":"512x512"}
    aifun.p1=obj["p1"].toString();
    aifun.p2=obj["p2"].toString();
    aifun.p3=obj["p3"].toString();
    aifun.p4=obj["p4"].toString();
    aifun.p5=obj["p5"].toString();
    aifun.p6=obj["p6"].toString();
    aifun.p7=obj["p7"].toString();
    aifun.p8=obj["p8"].toString();


    py::gil_scoped_acquire gil;
    try {
        py::module_ qiancao = py::module_::import("qiancao_sdk");
        py::object api = qiancao.attr("QQApi")(g_keyuuid);
        // 每次全新命名空间（`py::dict(模块.__dict__)` 是同一对象引用、不拷贝，等于把模块本体当 globals）
        py::dict exec_globals;
        exec_globals.attr("update")(py::module_::import("qq_api").attr("__dict__"));
        exec_globals["__builtins__"] = py::module_::import("builtins");
        exec_globals["msg"] = py::cast(ev);
        exec_globals["args"] = py::cast(aifun);
        exec_globals["__model__"] = mode.toStdString();
        exec_globals["api"] = api;
        py::exec(code.toStdString(), exec_globals);
        QString ret;
        if (exec_globals.contains("__result__"))
            ret = QString::fromStdString(py::str(exec_globals["__result__"]));

        return ret;
    } catch (const py::error_already_set &e) {
        return "[Python] Execute code error: " + QString::fromUtf8(e.what());
    } catch (const std::exception &e) {
        return "[Python] Execute code error: " + QString::fromUtf8(e.what());
    }
    return QString();

}


// 执行 AI 给出的 python 代码，**用 print 的输出当返回值**（run_python 专用）。
// 与公共的 python_code(code, ev) 的区别：
//   1) 每次执行都是全新命名空间：只把 qq_api 的公共名字拷一份进去，用户代码的赋值不会
//      留在模块里，上一次执行留下的全局变量这次也读不到。
//      公共那个写的是 `py::dict(模块.__dict__)`，看着像拷贝，其实 pybind11 判 PyDict_Check
//      通过就 inc_ref 复用同一个对象 —— exec_globals 就是模块本体，所以全局变量永远不清。
//   2) 返回值取 stdout（print），__result__ 只在没 print 任何东西时兜底。
QString python_code_print(const QString &py_code, const MessageEvent &ev)
{
    py::gil_scoped_acquire gil;

    // 先劫持 stdout，再执行；任何一条路径退出前都必须还原，否则整个进程的 print 都被吞掉
    py::object sys, old_stdout, sio;
    bool redirected = false;
    try {
        sys = py::module_::import("sys");
        old_stdout = sys.attr("stdout");
        sio = py::module_::import("io").attr("StringIO")();
        sys.attr("stdout") = sio;
        redirected = true;
    } catch (const std::exception &e) {
        return "[Python] 捕获输出失败：" + QString::fromUtf8(e.what());
    }

    QString errText;
    QString fallback;   // __result__ 兜底值
    try {
        py::dict g;   // 全新的空 dict（默认构造 = PyDict_New），不能省
        g.attr("update")(py::module_::import("qq_api").attr("__dict__"));
        g["__builtins__"] = py::module_::import("builtins");
        g["msg"] = py::cast(ev);
        g["api"] = py::module_::import("qiancao_sdk").attr("QQApi")(g_keyuuid);

        py::exec(py_code.toStdString(), g);

        if (g.contains("__result__"))
            fallback = QString::fromStdString(py::str(g["__result__"]));
    } catch (const py::error_already_set &e) {
        errText = QString::fromUtf8(e.what());
    } catch (const std::exception &e) {
        errText = QString::fromUtf8(e.what());
    }

    if (redirected) { try { sys.attr("stdout") = old_stdout; } catch (...) {} }

    QString out;
    try { out = QString::fromStdString(py::str(sio.attr("getvalue")())); } catch (...) {}
    out = out.trimmed();
    if (out.isEmpty()) out = fallback.trimmed();

    if (!errText.isEmpty()) {
        const QString msg = "[Python 异常] " + errText.trimmed();
        out = out.isEmpty() ? msg : out + "\n" + msg;
    }

    // print 太多会直接把上下文撑爆：超量就截断并注明，别整段塞回模型
    constexpr int kMaxOut = 20000;
    if (out.size() > kMaxOut) {
        const int dropped = out.size() - kMaxOut;
        out = out.left(kMaxOut) + QString("\n...(输出过长，已截断 %1 字符)").arg(dropped);
    }
    return out;
}


QString browseWeb(const QString &urlString) {


    auto f = NetManager::instance()->get(urlString);


    QString html = f.get();

    QTextDocumentFragment fragment = QTextDocumentFragment::fromHtml(html);
    QString plainText = fragment.toPlainText();

    plainText.replace(QRegularExpression("\\n{3,}"), "\n\n");
    plainText = plainText.trimmed();
    const int MAX_LENGTH = 700000;
    if (plainText.size() > MAX_LENGTH) {
        plainText = plainText.left(MAX_LENGTH) + "\n\n...(内容过长，已截断)";
    }

    return plainText;
}


QString 内置函数处理(const MessageEvent &ev,const QString &tool_name,const QString &args,const QString &model)
{
    QJsonParseError error;
    QJsonDocument doc = QJsonDocument::fromJson(args.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError) {
        return "调用函数时 参数错误\n";
    }
    QJsonObject obj=doc.object();
    QString res;
    QString p1 = obj["p1"].toString();
    if(tool_name== "dimg")
    {
        QString p2 =  obj["p2"].toString();
        QString targetPath = "image/" +QString::number(ev.appid)+"/"+p2;
        if (QFile::exists(targetPath)) return  "目标文件已存在，跳过：" + targetPath;
        if(p1.startsWith("http"))
        {
            QString err;
            if(downloadFile(p1,targetPath,err)){
                ai_bqbgl->meiju(QString::number(ev.appid));
                res = "添加表情包成功";
            }else res = "添加表情包失败 错误:"+err;
        }else{
            if (!QFile::exists(p1))  return "本地源文件不存在：" + p1;
            if (QFile::copy(p1, targetPath)) {
                ai_bqbgl->meiju(QString::number(ev.appid));
                res = "复制成功：" + targetPath;
            } else res = "复制失败，可能权限不足或磁盘已满";
        }
    }else if(tool_name == "rimg"){
        QFile file("image/" +QString::number(ev.appid)+"/"+p1);
        ai_bqbgl->meiju(QString::number(ev.appid));
        res = file.remove() ? "删除成功 上下文可能存在 下回合消失" : "删除失败可能不存在";
    }else if(tool_name == "llwye") res = browseWeb(p1);
    else if(tool_name=="write_log")
    {
        // 长期日志：按账号存一份，超上限自动丢最早的（见 ai/ailog.h）。
        // 写进去的内容下一轮请求会作为系统提示词的一部分回到 AI 手里，
        // 所以这里只回一个"写成功+当前占用"，不回灌正文，省上下文。
        const AiLog::AppendResult ar = AiLog::append(ev.appid, p1);
        if (!ar.ok) {
            res = "写入长期日志失败：" + ar.err;
        } else {
            res = QString("已写入长期日志（当前 %1/%2 字符，共 %3 条）")
                      .arg(ar.chars).arg(AiLog::maxChars()).arg(ar.count);
            if (ar.dropped > 0)
                res += QString("，因超出上限丢弃了最早的 %1 条").arg(ar.dropped);
        }
    }
    else if(tool_name=="dingshy")
    {
        QString pycode=QString("code_ai|||%1|||%2|||%3|||%4").arg(ev.user,ev.groupId,p1).arg(ev.type);
        res = schedule->add_byAi(p1,ev.appid,obj["p2"].toString(),1,pycode);
    }else if(tool_name=="getdings")
    {
        QString pycode;
        res = schedule->get_aids_list(ev.appid,ev.user);
    }else if(tool_name=="redings")
    {
        res = schedule->remov_ds_byai(ev.appid,p1.toInt());
    }else if(tool_name == "byss")
    {
        int y = obj["p2"].toInt();
        if(y<=0) y=1;
        res = browseWeb("https://cn.bing.com/search?q="+ QUrl::toPercentEncoding(p1) +"&first="+QString::number(y*10));
    }else if(tool_name == "run_python")
    {
        QString 设定 =R"(你的主要任务是审核下面python代码，有没有危害系统，恶意删除文件,覆盖某些系统文件,如果执行了 cmd命令 cmd指令有没有危害系统，
或者尝试下载网络文件 并且执行 等，注意有可能会下载东西 但是不执行就可以
代码通过 返回 '[通过]'，需要用户确认 返回 '[待确认]+说明可能的危害,因为用户可能也不懂',返回 '[拒绝]+理由\n\n下面是审核的python代码

)";
        // 第三参是超时毫秒（不是消息类型），传 0 走默认 180 秒（3 分钟）；以前误传 ev.type 被裁成 5 秒
        res = ai_ui->Ai_post(model,设定+p1,0);
        if(res.contains("[通过]"))
        {
            res = python_code_print(p1, ev);   // print 出来的内容即返回值
            if(res.isEmpty())
                res = "python执行完成 无输出（要返回值请用 print 打印）";
        }else if(res.contains("[待确认]") || res.contains("[拒绝]"))
        {}else{
            res = "[审核异常]" + res;
        }

    }else if(tool_name =="html_to_img")
    {
        QByteArray out;
        if(p1.startsWith("http"))
        {
            out = ScreenA->captureUrlSync(p1);
        }else{
            out = ScreenA->captureHtmlSync(p1);

        }
        if(!out.isEmpty())
        {
            QUuid uuid = QUuid::createUuid();
            res = "tmp/"+uuid.toString(QUuid::WithoutBraces)+".png";
            if(W_file(res,out))
            {
                res = "![]("+res+")";
            }   else{
                res.clear();
            }
        }

        if(res.isEmpty())
        {
            res = "未启动截图接口 请通知用户配置截图程序";
        }
    }
    return res;
}



QString AiWidget::Ai_posts(const MessageEvent &ev,int model_index,QJsonObject &sxw,int timeoutMs) //内部使用请勿公开
{
    QString err;
    int kswz = modelList[model_index].enabledInterfaceIndices.size();
    for(int n1=0 ;n1<kswz;++n1){
        int index2 =modelList[model_index].enabledInterfaceIndices[n1];
        auto &key = globalInterfaces[index2].keys;
        int len = key.size();
        for(int i2=0;i2< len;++i2)
        {
            int index = globalInterfaces[index2].key_index++;
            index = index % len;
            QString text =  Ai_post(ev,globalInterfaces[index2].url,key[index].key,sxw,err,timeoutMs);
            if(text.isEmpty()) continue;
            return text;
        }
    }


    return err;
}

QByteArray AiWidget::Ai_post3(const QString &url,const QString &key, QJsonObject &sxw,int timeoutMs)
{
    /*
    QJsonArray msgs = sxw["messages"].toArray();
    QJsonObject sxw2 = sxw;
    if (!msgs.isEmpty()) {
        QJsonObject lastMsg = msgs.last().toObject();
        QString role = lastMsg["role"].toString();
        if (role == "user") {
            QString content = lastMsg["content"].toString();
            content += 附加提示词;
            lastMsg["content"] = content;
            msgs[msgs.size() - 1] = lastMsg;
            sxw2["messages"] = msgs;
        }
    }
    */

    QByteArray jsonData = QJsonDocument(sxw).toJson(QJsonDocument::Compact);
    QHash<QString, QString> headers;
    headers.insert("Content-Type", "application/json");
    headers.insert("Authorization", "Bearer " + key);
    std::future<QByteArray> future = NetManager::instance()->post(url, jsonData, headers, timeoutMs);


    return future.get();
}

// 异步 POST：走 NetManager 的回调版接口，不占用发起线程。
// 回调在线程池线程执行（NetManager::CallbackOnPoolThread）。
void AiWidget::Ai_post3Async(const QString &url, const QString &key, const QJsonObject &sxw,
                             int timeoutMs, AiRawCb cb)
{
    QByteArray jsonData = QJsonDocument(sxw).toJson(QJsonDocument::Compact);

    QHash<QString, QString> headers;
    headers.insert("Content-Type", "application/json");
    headers.insert("Authorization", "Bearer " + key);

    NetManager::instance()->postAsync(url, jsonData, headers, timeoutMs,
        [cb](const QString &response, QNetworkReply::NetworkError err) {
            if (cb) cb(response.toUtf8());
        });
}

// 解析一次接口响应（同步 / 异步链路共用）
AiWidget::AiParseResult AiWidget::parseAiResponse(const QByteArray &response, const QString &key,
                                                  QJsonObject &sxw, QString &err, QJsonObject &obj)
{
    if (response.isEmpty()) {
        err += "接口返回空\n";
        return AiParseResult::Failed;
    }

    QJsonParseError error;
    QJsonDocument doc = QJsonDocument::fromJson(response, &error);
    if (error.error != QJsonParseError::NoError) {
        err += "接口返回错误json:" + error.errorString()+"\n";
        if (!key.isEmpty() && err.contains(key)) err = subTextReplace(err, key, "...");
        return AiParseResult::Failed;
    }
    obj = doc.object();

    QJsonObject obj2 = obj["error"].toObject();
    QString error_mes = obj2["message"].toString();
    if (error_mes.contains("token")) {
        if (sxw.contains("messages") && sxw["messages"].isArray()) {
            QJsonArray msgs = sxw["messages"].toArray();
            if (msgs.size() > 1) {
                msgs.removeAt(1);
                sxw["messages"] = msgs;
            }
        }
        return AiParseResult::TokenOverflow;
    }
    if (!error_mes.isEmpty()) {
        err += error_mes+"\n";
        return AiParseResult::Failed;
    }
    return AiParseResult::Ok;
}

// 按图片魔数判断格式，返回扩展名；不是常见图片格式返回空串
static QString detectImageExtByMagic(const QByteArray &img)
{
    if (img.startsWith("\xFF\xD8\xFF")) return "jpg";
    if (img.startsWith("\x89PNG"))      return "png";
    if (img.startsWith("GIF8"))         return "gif";
    if (img.size() > 12 && img.startsWith("RIFF") && img.mid(8,4) == "WEBP") return "webp";
    return QString();
}

// 解码落盘到 tmp/image/ai/<md5>.<ext>，返回相对路径；落盘失败返回空串
static QString saveImageByMd5(const QByteArray &img, const QString &ext)
{
    const QString md5 = QString::fromLatin1(
        QCryptographicHash::hash(img, QCryptographicHash::Md5).toHex());
    QDir().mkpath("tmp/image/ai");
    const QString relPath = "tmp/image/ai/" + md5 + "." + ext;
    if (!QFile::exists(relPath)) {             // 同一张图(md5 同)只落一次盘
        QFile f(relPath);
        if (!f.open(QIODevice::WriteOnly) || f.write(img) == -1)
            return QString();
    }
    return relPath;
}

// 识别绘图模型返回的内嵌 base64 图片，落盘换成本地路径。
// 只用在 handleAiResponse 里「写进上下文的 assistant 消息」上，
// 发送用的文本不经过这里。两道识别：
//   1) 标准格式：![alt](data:image/png;base64,....) —— 保留 alt 文本原样替换
//   2) 兜底：没有 data:image 前缀的裸 base64（有的模型直接吐码，或只包在
//      ![..](纯b64) 里）—— 超长 b64 串才尝试，解码后按魔数校验，是图片才
//      落盘替换；不是图片原样保留，交给下面的 10k 截断兜底
// b64 解不出来的整段替换成占位文本。最终长度超过 10k 截断，防止转换失败的
// 残渣混进上下文越积越大。
static QString normalizeInlineB64Images(const QString &content)
{
    QString out = content;

    // ---- 1) 标准格式 ----
    static const QRegularExpression rx(
        R"(!\[([^\]]*)\]\(\s*data:image/([a-zA-Z0-9.+-]+);base64,([A-Za-z0-9+/=\s]+)\))");
    QRegularExpressionMatchIterator it = rx.globalMatch(out);
    while (it.hasNext()) {
        QRegularExpressionMatch m = it.next();
        const QString alt = m.captured(1);
        QString ext = m.captured(2).toLower();
        QByteArray img = QByteArray::fromBase64(m.captured(3).remove('\n').remove('\r').toLatin1());
        if (img.isEmpty()) {                       // b64 解不出来：别让垃圾进上下文
            out.replace(m.captured(0), "![生成图片](图片数据无效)");
            continue;
        }
        if (ext == "jpeg") ext = "jpg";
        const QString relPath = saveImageByMd5(img, ext);
        if (relPath.isEmpty()) continue;
        out.replace(m.captured(0), QString("![%1](%2)").arg(alt, relPath));
    }

    // ---- 2) 裸 base64 兜底（无 data:image 前缀）----
    // 512 字符起步：正常中英文文本几乎不可能连续出现这么长的 b64 字符集
    static const QRegularExpression bareRx("[A-Za-z0-9+/=\\s]{512,}");
    it = bareRx.globalMatch(out);
    while (it.hasNext()) {
        QRegularExpressionMatch m = it.next();
        QByteArray img = QByteArray::fromBase64(m.captured(0).toLatin1());
        const QString ext = detectImageExtByMagic(img);
        if (ext.isEmpty()) continue;               // 不是图片：不动它
        const QString relPath = saveImageByMd5(img, ext);
        if (relPath.isEmpty()) continue;
        out.replace(m.captured(0), relPath);
    }

    if (out.size() > 10000) out = out.left(10000); // 防止异常内容撑爆上下文
    return out;
}
// 清掉历史上下文里残留的 data:image/...;base64 图片（早期版本把 b64 写进了 aidb 库，见 2026-12-13/12-18）：
// 解码落盘成 tmp/image/ai/<md5>.<ext>，image_url.url 换成本地路径。落库前跑，库里就再也不存 b64 了。
// 随后 convertContextImagesToBase64 在**落库之后**才跑（只作用于发给模型的请求副本），
// 所以这种「只有本地路径、没有 http 链接」的老图模型照样看得见。返回清掉的张数。
static int sanitizeB64ImagesInContext(QJsonObject &context)
{
    if (!context.contains("messages") || !context["messages"].isArray())
        return 0;
    int n = 0;
    QJsonArray msgs = context["messages"].toArray();
    for (int i = 0; i < msgs.size(); ++i) {
        QJsonObject msg = msgs[i].toObject();
        if (!msg["content"].isArray()) continue;
        QJsonArray content = msg["content"].toArray();
        bool changed = false;
        for (int j = 0; j < content.size(); ++j) {
            QJsonObject item = content[j].toObject();
            if (item["type"].toString() != QLatin1String("image_url")) continue;
            QJsonObject imageUrlObj = item["image_url"].toObject();
            const QString url = imageUrlObj["url"].toString();
            if (!url.startsWith(QLatin1String("data:image/"))) continue;
            const int comma = url.indexOf(QLatin1String(";base64,"));
            if (comma < 0) continue;
            QString ext = url.mid(11, comma - 11).toLower();     // "data:image/" 长 11
            if (ext == QLatin1String("jpeg")) ext = QStringLiteral("jpg");
            const QByteArray img = QByteArray::fromBase64(url.mid(comma + 8).toLatin1());  // ";base64," 长 8
            if (img.isEmpty()) continue;
            const QString relPath = saveImageByMd5(img, ext);
            if (relPath.isEmpty()) continue;
            imageUrlObj["url"] = relPath;
            item["image_url"] = imageUrlObj;
            content[j] = item;
            changed = true;
            ++n;
        }
        if (changed) {
            msg["content"] = content;
            msgs[i] = msg;
        }
    }
    if (n > 0) context["messages"] = msgs;
    return n;
}

static QString runActTags(QString text, const MessageEvent &ev, QQBotClient *bot, BotDB *db)
{
    QRegularExpression reAct("<(del|mt):([^>]*)>");
    QVector<QPair<QString, QString>> acts;
    auto it = reAct.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        acts.append(qMakePair(m.captured(1), m.captured(2)));
    }
    text.remove(reAct);
    if (!bot || !ev.bot_admin) return text;
    for (const auto &act : std::as_const(acts)) {
        if (act.first == "del") {           // 撤回：seq → 日志库里那条的 ch（平台消息id）
            Message dm;
            if (g_logdb[ev.type+1])
                g_logdb[ev.type+1]->readLog(QString::number(ev.appid),ev.groupId,
                                              act.second.toULongLong(),dm);
            if(!dm.ch.isEmpty())
                bot->delete_messages(ev.type,ev.groupId,dm.ch,[](auto, auto){ return; });
        } else {                            // 禁言：短id → 转 32 字节 openid
            const QStringList a = act.second.split(",");
            QString user;
            if(db) db->getOpenIdBySeqId(a.value(0).trimmed().toInt(),user);

            if(user.isEmpty()) continue;
            const qint64 sec = a.value(1).trimmed().toLongLong();

            if(ev.type==1)                  // 频道
                bot->set_mute(ev.groupId,user,sec);
            else                            // 群
            {
                bot->setGroupRestrictChatSetting(ev.groupId,user,static_cast<int>(sec),
                                                 [](const QString &resp, auto){
                    return;
                });
            }
        }
    }
    return text;
}

// ── <seq:N>：引用某条消息 ───────────────────────────────────────────────
// 提示词要求写成「<seq:123> 你说的什么鬼话」，但模型时不时会把它单独发一条。
// 平台侧「引用」必须带正文，只有引用会直接报错，所以补两道兜底：
//   · 整条只剩引用 → 当没内容，不发（不报错）；
//   · 拆段后某段只剩引用 → 把标记挂到相邻那段上，跟着正文一起发。
static bool isPureRefText(const QString &trimmed)
{
    // ⚠ msg_idx 的值是平台的 REFIDX_xxx（不是纯数字），所以这里只认「非 ] 的任意字符」；
    //   写成 \\d+ 的话真引用标记一个都匹配不上，整段标记会被当成正文发出去。
    static const QRegularExpression re(QStringLiteral("^(?:\\[ref,[^\\]]*\\]\\s*)+$"));
    return !trimmed.isEmpty() && re.match(trimmed).hasMatch();
}

// 把「只剩引用标记」的段合并到相邻段（优先并到后一条；后头没正文了就并到最后一条）。
// 整条全是引用时返回空表 —— 调用方拿到空表就不会发，也就不会撞平台报错。
static QStringList foldLooseRefSegments(const QStringList &segs)
{
    QString carry;                     // 摘下来待挂的引用标记（平台只认一个引用，多了就留第一个）
    QStringList out;
    for (const QString &s : segs) {
        const QString t = s.trimmed();
        if (t.isEmpty()) continue;
        if (isPureRefText(t)) {
            if (carry.isEmpty()) carry = t;
            continue;
        }
        out.append(carry.isEmpty() ? s : carry + s);   // 正文段原样保留（缩进/换行不动）
        carry.clear();
    }
    if (!carry.isEmpty() && !out.isEmpty())
        out.last() += carry;
    return out;
}

// <seq:N> → 那条消息的引用标记 [ref,msg_idx=…]（发送前由 get_ref 解析成真正的引用）。
// 读不到原消息（seq 过期 / 跨会话）就只把标签删掉，绝不留下半截标记。
// ⚠ 模型写这个标签的格式很飘（`<seq: 12>`、`<SEQ:12>`、`<seq:12 >`），所以按正则认，别用固定串 replace，
//   否则没替换掉的那半截会当正文被单独发出去。
static void applySeqTag(QString &text, const MessageEvent &ev)
{
    // 单独成段：整段只有一个 <seq:N>（前后允许空白）
    static const QRegularExpression reAlone(QStringLiteral("^\\s*<seq:\\s*\\d+\\s*>\\s*$"),
                                            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression reTag(QStringLiteral("<seq:\\s*(\\d+)\\s*>"),
                                          QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression reAny(QStringLiteral("<seq:[^>]*>"),
                                          QRegularExpression::CaseInsensitiveOption);

    if (!text.contains(QStringLiteral("<seq:"), Qt::CaseInsensitive)) return;   // 没标签，原样不动

    // ① 先按 |#|#| 分割
    QStringList segs = text.split(QStringLiteral("|#|#|"));

    // ② 单独成段的 <seq:N> 并到下一条正文上
    //    「<seq:12>|#|#|你说的啥」→「<seq:12>你说的啥」；
    //    后面没正文了（「嗯|#|#|<seq:12>」）就并到上一条末尾；整条只有标签 → segs 变空，调用方不发。
    for (int k = 0; k < segs.size(); ) {
        if (!reAlone.match(segs.at(k)).hasMatch()) { ++k; continue; }
        const QString tag = segs.at(k).trimmed();
        segs.removeAt(k);
        if (k < segs.size())
            segs[k] = tag + segs.at(k);           // 并到下一条前面
        else if (!segs.isEmpty())
            segs.last() += tag;                   // 没有下一条了就并到上一条
        // 剩余为空：整条只有这个标签，保持空表
    }

    // ③ 再把每段里的 <seq:N> 转成那条消息的引用标记（分段转，多个段各自带引用都合法）
    for (QString &seg : segs) {
        const QRegularExpressionMatch m = reTag.match(seg);
        if (!m.hasMatch()) { seg.remove(reAny); continue; }   // 只有写歪的 <seq:xxx>：删掉，别发出去

        const uint64_t seqid = m.captured(1).toULongLong();
        int index = ev.type + 1;
        Message msg;
        if (g_logdb[index])
            g_logdb[index]->readLog(QString::number(ev.appid), ev.groupId, seqid, msg);

        seg.replace(m.capturedStart(), m.capturedLength(), msg.hf.trimmed());  // 读不到原消息就是空
        seg.remove(reAny);                                            // 多出来的 / 写歪的一律删掉
    }

    text = segs.join(QStringLiteral("|#|#|"));
}

static QString joinShortSeg(const QString &a, const QString &b)
{
    static const QString punc = QStringLiteral("，。！？；：、,.!?;:…～~）)」》\"'");
    static const QRegularExpression reTail(          // 一段文本末尾连续的标签（含中间空白）
        QStringLiteral("(?:\\[[^\\]]*\\]|!\\[[^\\]]*\\]\\([^)]*\\)|<[^>]*>|\\s)+$"));

    const QString s = a.trimmed();
    if (s.isEmpty()) return s + b;

    const QRegularExpressionMatch m = reTail.match(s);
    const int tailStart = m.hasMatch() ? m.capturedStart() : s.size();
    const QString body = s.left(tailStart).trimmed();     // 标签前面真正的正文
    const QString tail = s.mid(tailStart);                // 标签原样带上（含空白）
    if (body.isEmpty()) return s + b;                     // 整段只有标签：直接拼，不加逗号
    if (punc.contains(body.at(body.size() - 1))) return body + tail + b;
    return body + QStringLiteral("，") + tail + b;
}

// 按 |#|#| 切段，并把「太短的段（少于5个字）」并到下一条一起发 —— 一句话就俩字没必要单独发一条。
// 最后一段没有下一条，就并到上一段。两条发送链（同步 beginAiStep / 异步 flushPendingMessagesTail）都走这里。
static QStringList splitReplySegments(const QString &reply)
{
    QStringList text = foldLooseRefSegments(reply.split("|#|#|"));
    for (int k = 0; k + 1 < text.size(); ) {
        if (text.at(k).trimmed().size() < 5) {
            text[k + 1] = joinShortSeg(text.at(k), text.at(k + 1));
            text.removeAt(k);
        } else {
            ++k;
        }
    }
    if (text.size() > 1 && text.last().trimmed().size() < 5) {
        const int last = text.size() - 1;
        text[last - 1] = joinShortSeg(text.at(last - 1), text.at(last).trimmed());
        text.removeLast();
    }
    return text;
}

// ![img](路径)：路径自己带了目录（含 / 或 \）就原样保留，只有纯文件名才补 image/<appid>/ 前缀。
// 否则模型照着提示词写 image/<appid>/a1.jpg 时会被再拼一层，变成 image/<appid>/image/<appid>/a1.jpg。
// 顺带把模型写成 ![ima](…) 的纠正成 ![img](…)。两条发送链共用。
static void fixImgPath(QString &text, const QString &appid)
{
    static const QRegularExpression re(QStringLiteral("!\\[im(?:g|a)\\]\\(([^)\\r\\n]*)\\)"));
    QRegularExpressionMatchIterator it = re.globalMatch(text);
    if (!it.hasNext()) return;                    // 没有图片标记，原样不动

    QString out;
    out.reserve(text.size() + 32);
    int last = 0;
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString p = m.captured(1).trimmed();
        out += text.midRef(last, m.capturedStart() - last);
        const bool hasDir = p.contains(QLatin1Char('/')) || p.contains(QLatin1Char('\\'));
        out += QStringLiteral("![img](")
               + (hasDir ? p : QStringLiteral("image/") + appid + QLatin1Char('/') + p)
               + QLatin1Char(')');
        last = m.capturedEnd();
    }
    out += text.mid(last);
    text = out;
}

// 一次 AI 响应的前半段（同步 / 异步两条链路共用）：
//   解析 choices → 追加 assistant 消息进上下文 → 把这一轮要说的正文发出去（异步串行，不阻塞）。
// 返回 false = 已经彻底结束（ret 里填好了失败原因），调用方直接返回/回调即可。
bool AiWidget::beginAiStep(const QJsonObject &obj, const MessageEvent &ev, QJsonObject &sxw,
                           AiStepResult &ret, QJsonArray &toolCalls, QString &text)
{
    ret = AiStepResult();

    QJsonArray arr = obj["choices"].toArray();
    if (arr.isEmpty()) {
        ret.finished = true;
        ret.failed   = true;
        ret.err      = "返回的 choices 为空 请确认接口是否正确\n接口返回:\n"+QJsonDocument(obj).toJson().left(200);
        return false;
    }
    QJsonObject obj2 = arr.at(0).toObject();
    QJsonObject obj3 = obj2["message"].toObject();

    const QJsonArray arr2 = obj3["tool_calls"].toArray();
    obj3.remove("reasoning_content");
    text = normalizeInlineB64Images(obj3["content"].toString());

    obj3["content"] = text;

    if (sxw.contains("messages") && sxw["messages"].isArray()) {
        QJsonArray msgs = sxw["messages"].toArray();
        if(arr2.size()==0)
            obj3.remove("tool_calls");
        msgs.append(obj3);
        sxw["messages"] = msgs;
    }

    toolCalls = arr2;
    if (arr2.isEmpty()) return true;   // 没有工具调用：调用方把 text 当结果就完事

    // 有工具调用 → 先把这一轮的正文发出去。
    // 异步串行发送：上一条的回调回来了再发下一条，全程不阻塞当前线程
    // （原来是 send_msgAsync + doWork(1000) 同步等）。bot 用 QPointer 兜底：
    // 回调要等一个网络往返，期间机器人可能被删/切换，裸指针会变野指针。
    if (!text.isEmpty() && m_botClients.contains(ev.appid)) {
        QQBotClient *bot = m_botClients.value(ev.appid);

        if (bot) {
            QPointer<QQBotClient> botSafe(bot);
            auto texts = std::make_shared<QStringList>();
            BotDB *db = g_botdb.value(ev.appid);
            fixImgPath(text, bot->m_info->appid);   // 路径已带目录的不再加 image/<appid>/ 前缀

            QStringList atlist = takeAllTextMiddle(text,"<@",">",false);//将短id转 unid
            if(atlist.size()!=0 && db)
            {
                for( auto &uid : atlist)
                {
                    QString user;
                    db->getOpenIdBySeqId(uid.toInt(),user);
                    if(user.isEmpty())
                    {
                        text.remove("<@"+uid+">");
                    }else
                        text.replace("<@"+uid+">","<@"+user+">") ;
                }
            }

            applySeqTag(text, ev);

            // 撤回 <del:N> / 禁言 <mt:短id,秒>（标签删掉；不是管理员就只删标签不执行）
            text = runActTags(text, ev, bot, db);

            if (bot->m_info->niren) {

                for (const QString &s : splitReplySegments(text))
                    if (!s.isEmpty()) texts->append(s);

            } else if (!text.isEmpty() && !isPureRefText(text.trimmed())) {
                // 整条就一个引用标记（模型单发了 <seq:N>）：引用必须带正文，发了平台报错 → 干脆不发
                texts->append(text);
            }

            auto sendStep = std::make_shared<AsyncStep>();
            sendStep->fn = [botSafe, ev, texts](const AsyncStepPtr &self, int i, int) {
                if (!botSafe) return;              // 机器人已失效，整链结束
                if (i >= texts->size()) return;    // 全部发完
                QString t = texts->at(i);
                botSafe->send_msgAsync(ev.type, ev.groupId, "[AI系统]", t, ev.msgId,
                                       0, false, 0, false,
                    [self, i](const QString &, QNetworkReply::NetworkError) {
                        self->fn(self, i + 1, 0);  // 无论成败都继续下一条（与旧行为一致）
                    });
            };
            sendStep->fn(sendStep, 0, 0);
            text = QString();
        }
    }
    return true;
}

// 工具循环（同步 / 异步共用）：一条条跑 tool_calls，跑完再 done。
//   插件工具 → 交给 inv（同步链路=阻塞等，异步链路=回调等），结果回来接着跑下一条；
//   内置函数 → 就地同步处理（本来就是同步的）。
// 收尾：调成功过工具 → done(finished=false)（带新上下文再发一轮）；
//       一个都没调成 → done(finished=true, text=textIn)。
void AiWidget::runToolLoop(const QJsonArray &calls, const MessageEvent &ev,
                           std::shared_ptr<QJsonObject> sxw, const QString &textIn,
                           PluginToolInvoker inv, std::function<void(AiStepResult)> done)
{
    // 用 shared_ptr 持有上下文：递归续跑时只有这里一直抓着它，避免被提前释放。
    auto okFlag = std::make_shared<bool>(false);

    auto step = std::make_shared<AsyncStep>();
    step->fn = [this, calls, ev, sxw, textIn, inv, done, okFlag]
               (const AsyncStepPtr &self, int i, int) {
        QJsonObject &ctx = *sxw;

        for (; i < calls.size(); ++i) {
            const QJsonObject a = calls.at(i).toObject();
            const QJsonObject function = a["function"].toObject();
            const QString tool_name = function["name"].toString();
            const QString args      = function["arguments"].toString();
            const QString callID    = a["id"].toString();

            // ---- 插件工具（「插件工具」页里勾选的插件指令）----
            // 名字对上了就交给 inv 去调那个插件，不走下面的内置函数 / 自写 Python 函数表；
            // 返回给 AI 的文本有三种来源：插件同步返回值 / 被拦截到的它自己发的消息 / 错误说明。
            {
                PluginToolItem ptItem;
                bool isPluginTool = false;
                bool pluginToolDenied = false;   // 认到了名字，但当前机器人没勾
                {
                    QMutexLocker lk(&m_pluginToolsMutex);
                    const auto pit = m_pluginToolByName.constFind(tool_name);
                    if (pit != m_pluginToolByName.constEnd()) {
                        const int ti = pit.value();
                        if (ti >= 0 && ti < m_pluginTools.size()) {
                            ptItem = m_pluginTools.at(ti);
                            isPluginTool = true;
                            // 勾选是按机器人的：这台没勾就不执行（get_tools 本来也不会发给它，
                            // 这里防模型自己编名字）。不做的话 A 号勾的工具 B 号也能调。
                            pluginToolDenied = !pluginToolEnabledFor(ptItem, ev.appid);
                        }
                    }
                }
                if (isPluginTool && pluginToolDenied) {
                    // 回一条 tool 结果把话说明白：留着这条 tool_call 没有回应，下一轮请求会被接口拒
                    if (ctx.contains("messages") && ctx["messages"].isArray()) {
                        QJsonArray msgs = ctx["messages"].toArray();
                        QJsonObject toolMsg;
                        toolMsg["role"] = "tool";
                        toolMsg["content"] = QString("当前机器人没有启用工具 %1，本次没有执行").arg(tool_name);
                        toolMsg["tool_call_id"] = callID;
                        toolMsg["name"] = tool_name;
                        msgs.append(toolMsg);
                        ctx["messages"] = msgs;
                    }
                    *okFlag = true;
                    continue;                       // 下一个 tool_call
                }
                if (isPluginTool && inv) {
                    // 结果回来（同步立刻 / 异步稍后）→ 追加 tool 消息 → 继续下一个 tool_call
                    inv(ptItem, args, ev,
                        [this, sxw, self, i, tool_name, callID, args, okFlag, ptItem, ev]
                        (const QString &data) {
                            QJsonObject &ctx = *sxw;
                            AppendEventLog(QString("[%1]Ai调用插件工具:%2(%3)\n参数：%4\n\n结果：%5")
                                               .arg(ev.appid)
                                               .arg(tool_name, ptItem.key, args, data));
                            if (ctx.contains("messages") && ctx["messages"].isArray()) {
                                QJsonArray msgs = ctx["messages"].toArray();
                                QJsonObject toolMsg;
                                toolMsg["role"] = "tool";
                                toolMsg["content"] = data;
                                toolMsg["tool_call_id"] = callID;
                                toolMsg["name"] = tool_name;
                                msgs.append(toolMsg);
                                ctx["messages"] = msgs;
                            }
                            *okFlag = true;
                            self->fn(self, i + 1, 0);
                        });
                    return;   // 挂起：异步时线程立刻回去，同步时 cb 已经在上面的调用里跑完了
                }
            }

            QString data = 内置函数处理(ev,tool_name,args,ctx["model"].toString());
            if(!data.isEmpty())
            {
                AppendEventLog(QString("[%1]执行函数:%2\n参数：%3\n\n结果：%4").arg(ev.appid).arg(tool_name,args,data));
                QJsonArray msgs = ctx["messages"].toArray();
                QJsonObject toolMsg;
                toolMsg["role"] = "tool";
                toolMsg["content"] = data;
                toolMsg["tool_call_id"] = callID;
                toolMsg["name"] = tool_name;
                if (tool_name == "run_python" && data.contains("[待确认]"))
                {
                    toolMsg["pycode"]=function;
                }
                msgs.append(toolMsg);
                ctx["messages"] = msgs;
                if (tool_name == "run_python" && data.contains("[待确认]"))
                {
                    int index = accinfo(ev.appid);
                    QString keyboard;
                    if(index>=0)
                    {
                        if (m_accounts[index]->admin.isEmpty()) {
                            keyboard = "\n未设置管理员，请在框架设置管理员后再试。本次审核无效，Python代码不会执行。";
                        } else {
                            keyboard = R"(#b:#{"keyboard":{"content":{"rows":[{"buttons":[{"action":{"data":"同意%1","enter":true,"permission":{"type":2},"type":2,"unsupport_tips":"不支持"},"id":"1","render_data":{"label":"同意","style":1,"visited_label":"同意"}},{"action":{"data":"拒绝%2","permission":{"type":2},"type":2,"unsupport_tips":"不支持"},"id":"2","render_data":{"label":"拒绝","style":1,"visited_label":"拒绝"}}]}]}}}#b:#)";
                            keyboard = keyboard.arg(ev.user, ev.user);
                        }
                    }else{
                        keyboard = "\n未设置管理员，请在框架设置管理员后再试。本次审核无效，Python代码不会执行。";
                    }

                    AiStepResult r;
                    r.finished = true;
                    r.text = data + keyboard;  // 审核信息 + 键盘
                    done(r);
                    return;
                }
                *okFlag = true;
            }else{
                for (const auto &fun : std::as_const(functionList)) {
                    if (fun.funcName != tool_name) continue;
                    data = _tools(fun.code, args, ev,ctx["model"].toString());

                    if (data.isEmpty()) {
                        data = "函数返回空";
                    }
                    AppendEventLog(QString("[%1]Ai执行函数:%2:结果：%3").arg(ev.appid).arg(tool_name,data));
                    if (ctx.contains("messages") && ctx["messages"].isArray()) {
                        QJsonArray msgs = ctx["messages"].toArray();
                        QJsonObject toolMsg;
                        toolMsg["role"] = "tool";
                        toolMsg["content"] = data;
                        toolMsg["tool_call_id"] = callID;
                        toolMsg["name"] = tool_name;
                        msgs.append(toolMsg);
                        ctx["messages"] = msgs;
                    }
                    if(fun.interrupt) {
                        AiStepResult r;
                        r.finished = true;
                        r.text = data;
                        done(r);
                        return;
                    }
                    *okFlag = true;
                    break;
                }
            }
        }

        AiStepResult r;
        if (*okFlag) {
            done(r);                 // finished=false → 带着新上下文再发一轮
        } else {
            r.finished = true;
            r.text = textIn;
            done(r);
        }
    };

    step->fn(step, 0, 0);
}

// 同步外壳：内部用「阻塞调用器」，runToolLoop 一返回 done 就已经被调过了。
AiWidget::AiStepResult AiWidget::handleAiResponse(const QJsonObject &obj, const MessageEvent &ev, QJsonObject &sxw)
{
    AiStepResult ret;
    QJsonArray toolCalls;
    QString text;
    if (!beginAiStep(obj, ev, sxw, ret, toolCalls, text)) return ret;
    if (toolCalls.isEmpty()) {
        ret.finished = true;
        ret.text = text;
        return ret;
    }

    AiStepResult out;
    // 借用调用方的 sxw（不接管所有权，空删除器）→ 和异步版统一走 shared_ptr
    std::shared_ptr<QJsonObject> sxwRef(&sxw, [](QJsonObject *){});
    runToolLoop(toolCalls, ev, sxwRef, text,
        [this](const PluginToolItem &it, const QString &args, const MessageEvent &e,
               std::function<void(const QString &)> cb) {
            const QString data = runPluginTool(it, args, e);
            if (cb) cb(data);
        },
        [&out](AiStepResult r) { out = r; });
    return out;
}

QString AiWidget::Ai_post(const MessageEvent &ev, const QString &url, const QString &key, QJsonObject &sxw, QString &err, int timeoutMs)
{

    if (!ev.msg.isEmpty()) {
        if (sxw.contains("messages") && sxw["messages"].isArray()) {
            QJsonArray msgs = sxw["messages"].toArray();
            QJsonObject userMsg;
            userMsg["role"] = "user";
            userMsg["content"] = ev.msg;
            msgs.append(userMsg);
            sxw["messages"] = msgs;
        }
    }

    for(int i=0; i<10; ++i) {
        QJsonObject obj;
        for(int i2=0; i2<3; ++i2) {

            QByteArray response = Ai_post3(url, key, sxw, timeoutMs);
            //qDebug() <<response;
            AiParseResult r = parseAiResponse(response, key, sxw, err, obj);
            if (r == AiParseResult::TokenOverflow) continue;   // 删了一条历史，重试
            if (r == AiParseResult::Failed) return QString();
            break;
        }

        AiStepResult s = handleAiResponse(obj, ev, sxw);
        if (!s.finished) continue;
        if (s.failed) {
            err += s.err;
            return QString();
        }
        return s.text;
    }
    return QString();
}

// 异步核心：把上面那个「3 次重试 × 最多 10 轮工具调用」的循环拆成状态机。
// sxw / err 用 shared_ptr 持有 —— 整条链会跨线程接着往下走，不能放栈上。
//
// AsyncStep 把「自己」以参数形式传给 lambda：
//   - 嵌套 lambda 里捕获 self 是合法的（self 是外层 lambda 的形参，不是更外层的局部变量）；
//   - fn 本身不持有指向自己的引用，所以不会循环引用；
//   - 在途请求的回调强引用 self → 请求期间一定活着；跑完自动释放。
void AiWidget::Ai_postAsyncCore(const MessageEvent &ev, const QString &url, const QString &key,
                                std::shared_ptr<QJsonObject> sxw, std::shared_ptr<QString> err,
                                int timeoutMs, AiReplyCb cb)
{
    auto step = std::make_shared<AsyncStep>();

    step->fn = [this, ev, url, key, sxw, err, timeoutMs, cb]
               (const std::shared_ptr<AsyncStep> &self, int round, int retry) {
        if (round >= 10) {                 // 工具调用轮次用尽
            if (cb) cb(QString());
            return;
        }

        Ai_post3Async(url, key, *sxw, timeoutMs,
            [this, ev, url, key, sxw, err, timeoutMs, cb, self, round, retry](const QByteArray &response) {
                QJsonObject obj;
                AiParseResult r = parseAiResponse(response, key, *sxw, *err, obj);
                if (r == AiParseResult::Failed) {
                    if (cb) cb(QString());
                    return;
                }
                if (r == AiParseResult::TokenOverflow && retry + 1 < 3) {
                    self->fn(self, round, retry + 1);
                    return;
                }
                // 三次都超 token：和同步版一样，带着最后一次的 obj 往下走
                // （choices 为空 → 记错并返回空，让 Ai_postsAsyncCore 换 key）
                //
                // 插件工具调用是**阻塞**的：没返回值时在这里同步等最多 3 秒，
                // 拿不到就让 AI 自己说明，不再搞挂起续延那一套。
                AiStepResult s = handleAiResponse(obj, ev, *sxw);
                if (!s.finished) {
                    self->fn(self, round + 1, 0);
                    return;
                }
                if (s.failed) {
                    *err += s.err;
                    if (cb) cb(QString());
                    return;
                }
                if (cb) cb(s.text);
            });
    };

    step->fn(step, 0, 0);   // (第几轮, 第几次重试)
}

void AiWidget::Ai_postAsync(const MessageEvent &ev, const QString &url, const QString &key,
                            const QJsonObject &sxw, int timeoutMs, AiReplyCb cb)
{
    auto sxwPtr = std::make_shared<QJsonObject>(sxw);

    if (!ev.msg.isEmpty()) {
        if (sxwPtr->contains("messages") && (*sxwPtr)["messages"].isArray()) {
            QJsonArray msgs = (*sxwPtr)["messages"].toArray();
            QJsonObject userMsg;
            userMsg["role"] = "user";
            userMsg["content"] = ev.msg;
            msgs.append(userMsg);
            (*sxwPtr)["messages"] = msgs;
        }
    }

    Ai_postAsyncCore(ev, url, key, sxwPtr, std::make_shared<QString>(), timeoutMs, std::move(cb));
}

// 异步版 Ai_post(model, msg, timeoutMs)：和同步版只差「等待方式」，
// 模型名解析、上下文构造、图片下载/转 base64 与同步版完全一致，
// 请求阶段走 Ai_postsAsync（逐接口逐 key 重试逻辑全继承）。
// cb 一定被调用一次：配置错误传错误文案，总失败传 Ai_postsAsync 累积的错误串。
void AiWidget::Ai_postAsync(const QString &model, const QString &msg, int timeoutMs, AiReplyCb cb)
{
    int index = -1;
    for (int i = 0; i < modelList.size(); ++i) {
        if (modelList[i].name == model) { index = i; break; }
    }
    if (index == -1) {
        if (cb) cb("【" + model + "】 在模型列表不存在 请配置模型后试试");
        return;
    }
    if (modelList[index].enabledInterfaceIndices.isEmpty()) {
        if (cb) cb("【" + model + "】 未设置接口 请配置接口后试试");
        return;
    }

    QJsonObject obj;
    obj["model"] = model;
    appendPendingMessageToContext(obj, parseImageTagsAndDownload(msg)); //下载
    migrateImagesToKgCdn(obj);                                          //转存图床
    convertContextImagesToBase64(obj);

    if (timeoutMs <= 0) timeoutMs = 180000;
    if (timeoutMs <= 5000) timeoutMs = 5000;
    Ai_postsAsync(MessageEvent(), index, obj, timeoutMs, std::move(cb));
}

// 异步版 Ai_posts：逐个接口、逐个 key 试；全部失败时把累积的错误串回调出去（同步版 return err）
void AiWidget::Ai_postsAsync(const MessageEvent &ev, int model_index, const QJsonObject &sxw,
                             int timeoutMs, AiReplyCb cb)
{
    // 注意：内部会复制一份上下文，调用方拿不到请求过程中新增的消息。
    // 需要拿到更新后上下文的地方（flushPendingMessagesTail）请用 Ai_postsAsyncCore。
    Ai_postsAsyncCore(ev, model_index, std::make_shared<QJsonObject>(sxw), timeoutMs, std::move(cb));
}

void AiWidget::Ai_postsAsyncCore(const MessageEvent &ev, int model_index,
                                 std::shared_ptr<QJsonObject> sxwPtr, int timeoutMs, AiReplyCb cb)
{
    if (model_index < 0 || model_index >= modelList.size()) {
        if (cb) cb(QString());
        return;
    }

    auto err = std::make_shared<QString>();

    auto step = std::make_shared<AsyncStep>();   // (第几个接口, 第几个 key)

    step->fn = [this, ev, model_index, sxwPtr, err, timeoutMs, cb]
               (const std::shared_ptr<AsyncStep> &self, int n1, int i2) {
        auto next = [self](int a, int b) { self->fn(self, a, b); };

        if (model_index >= modelList.size()) {
            QString iserr = "【err】" + *err;
            if (cb)
                cb(iserr);
            return;
        }
        const QList<int> indices = modelList.at(model_index).enabledInterfaceIndices;
        if (n1 >= indices.size()) {
            QString iserr = "【err】模型："+modelList.at(model_index).name+" 错误信息"+*err;
            if (cb)
                cb(iserr);

            return;
        }

        int index2 = indices.at(n1);
        if (index2 < 0 || index2 >= globalInterfaces.size()) { next(n1 + 1, 0); return; }

        InterfaceData &iface = globalInterfaces[index2];
        const int len = iface.keys.size();
        if (len == 0 || i2 >= len) { next(n1 + 1, 0); return; }

        int index = iface.key_index++;
        index = index % len;
        const QString url = iface.url;
        const QString k   = iface.keys.at(index).key;

        Ai_postAsyncCore(ev, url, k, sxwPtr, err, timeoutMs,
            [cb, self, n1, i2](const QString &text) {
                if (text.isEmpty()) {          // 这个 key 没出内容，换下一个
                    self->fn(self, n1, i2 + 1);
                    return;
                }
                if (cb) cb(text);
            });
    };

    step->fn(step, 0, 0);
}
// ================= 群决策：可选的独立决策模型 + 接口格式探测 =================
// 咸鱼 AI 的结构化决策接口（文档 https://allgpt.apifox.cn/528549547e0）：
//   POST <base>/v1/systemone
//   { "model": "...", "state": "当前情况文本",
//     "questions": { "reply": { "type":"choice", "instructions":"...",
//                               "criteria": { "reply":"...", "skip":"..." } } } }
//   → { "answers": { "reply": { "type":"choice", "choice":"reply|skip",
//                               "confidence":0.82, ... } } }
//
// 同一个接口可能只支持 OpenAI 兼容的 chat/completions，也可能支持这个 systemone。
// 所以在接口配置里存一个 apiKind（0 未探测 / 1 只会 chat / 2 认 systemone）：
// 第一次拿这个接口发决策时探一次，结果写进 data/model_config.json，之后直接按记下的格式走。

// 接口地址本身就是 .../systemone → 这条接口是「决策专用」的，chat/completions
// 根本走不了它（发过去只会被回一句 "does not accept the request field messages"）。
// 判断「能不能走 chat」和「要不要发 systemone」都得先看这个，别只看 apiKind ——
// apiKind 是历史探测留下的标记，接口地址一改它就过期了。
static bool isSystemoneUrl(const QString &url)
{
    const QUrl u(url.trimmed());
    if (!u.isValid() || u.host().isEmpty())
        return false;
    static const QRegularExpression sysTail(QStringLiteral("(?:^|/)systemone/?$"),
                                            QRegularExpression::CaseInsensitiveOption);
    return sysTail.match(u.path()).hasMatch();
}

// 决策地址就取「模型绑定的那个接口」的地址，不另外指定、也不自己猜：
//   · 已经是 .../systemone 的 → 原样用（接口里绑的就是决策链接）
//   · 是 .../chat/completions 的 → 同层换成 .../systemone（老配置自动适配）
//   · 其它形状 → 也原样发，不拼 /v1、不生成第二候选
//     （以前会补一个 /v1/systemone 再试一发，等于替用户瞎改地址，
//       试错了还可能把好接口记成「只认 chat」）
static QString systemoneUrlFor(const QString &ifaceUrl)
{
    const QUrl u(ifaceUrl.trimmed());
    if (!u.isValid() || u.host().isEmpty())
        return QString();

    const QString path = u.path();

    static const QRegularExpression sysTail(QStringLiteral("(?:^|/)systemone/?$"),
                                            QRegularExpression::CaseInsensitiveOption);
    if (sysTail.match(path).hasMatch())
        return u.toString();                    // 就是决策链接，一个字都不动

    static const QRegularExpression chatTail(QStringLiteral("(?:^|/)chat/completions?/?$"),
                                             QRegularExpression::CaseInsensitiveOption);
    if (!chatTail.match(path).hasMatch())
        return u.toString();                    // 不是标准 chat 地址，同样原样发

    QString base = path;
    base.remove(chatTail);
    while (base.endsWith(QLatin1Char('/'))) base.chop(1);

    QUrl m(u);
    m.setPath(base + QStringLiteral("/systemone"));
    m.setQuery(QString());
    m.setFragment(QString());
    return m.toString();
}

// state 留多少字。注意这里不是「请求体 1MiB」的限制（1MiB ≈ 30 万汉字，永远撞不到），
// 真正卡人的是上游「决策小模型」（文档示例 NeoHorse-Jev-4B）的上下文窗口：
// 20000 字中文 ≈ 一两万 token，小模型直接吃不下 → 站点只回一句
// {"detail":"Task request failed"}（看着像"任务失败"，其实上游模型已经挂了）。
// 判断「有没有人叫我」只要最近几百字，留 4000 已经很宽裕。
static const int kJueceStateMaxLen = 4000;

// 决策提示词末尾「下面是用户给你的角色设定：」这个分隔标记，两处共用：
// 拼提示词的地方（flushPendingMessages）和摊平 state 的地方（jueceStateText）必须一致，
// 否则 systemone 那边摘不出设定、会当成纯提示词整条丢掉。
static const QString kJueceSettingMark = QStringLiteral("下面是用户给你的角色设定：");

// 把上下文摊平成 systemone 的 state 文本（它只吃一段纯文本，没有 messages 数组）
static QString jueceStateText(const QJsonObject &context, int maxLen)
{
    QStringList lines;
    QString settingLine;      // 角色设定单独存：它不能跟着 maxLen 一起被「留最近的」裁掉
    const QJsonArray msgs = context.value(QStringLiteral("messages")).toArray();
    for (const QJsonValue &v : msgs) {
        const QJsonObject m = v.toObject();
        const QString role = m.value(QStringLiteral("role")).toString();
        QString text;
        const QJsonValue c = m.value(QStringLiteral("content"));
        if (c.isString()) {
            text = c.toString();
        } else if (c.isArray()) {
            for (const QJsonValue &pv : c.toArray()) {
                const QJsonObject po = pv.toObject();
                if (po.value(QStringLiteral("type")).toString() == QLatin1String("image_url"))
                    text += QStringLiteral("[图片]");
                else
                    text += po.value(QStringLiteral("text")).toString();
            }
        }
        if (role == QLatin1String("system")) {
            // 「你是群聊对话中决策AI…回复【提到】」那整段提示词对 systemone 没用：
            // 要不要接话的判断标准已经写在 questions.reply.criteria 里了，模型只需要看对话。
            // 只把提示词末尾附的「角色设定」摘出来（criteria 里有「和我的设定相关」这条，
            // 设定丢了就没法判断），而且设定本身也只要前 800 字。
            const int at = text.indexOf(kJueceSettingMark);
            if (at < 0) continue;                       // 纯提示词，整条丢掉
            const QString setting = text.mid(at + kJueceSettingMark.size()).trimmed();
            if (setting.isEmpty()) continue;
            settingLine = QStringLiteral("角色设定: ") + setting.left(800);
            continue;
        }
        lines << role + QStringLiteral(": ") + text;
    }

    QString s = lines.join(QLatin1Char('\n'));
    if (maxLen > 0 && s.size() > maxLen)
        s = s.right(maxLen);                // 超长留最近的
    if (!settingLine.isEmpty())
        s = settingLine + QLatin1Char('\n') + s;
    return s;
}

// 接口报错里出现这些词 → 说明它根本不认 systemone（而不是限流/网络抖）
static bool systemoneLooksUnsupported(const QString &errMsg)
{
    const QString m = errMsg.toLower();
    static const char *kWords[] = { "not found", "404", "does not exist", "unsupported",
                                    "unknown", "no route", "method not allowed", "405",
                                    "invalid", "无效", "不支持", "没有" };
    for (const char *w : kWords) {
        if (m.contains(QString::fromUtf8(w)))
            return true;
    }
    return false;
}

// 解析一次 systemone 响应：有 answers.reply → ok；合法 JSON 但没有 answers → 接口不认；
// 空 / 非 JSON（网络失败、超时）→ 临时失败，别动接口的格式标记。
static JueceSystemoneResult parseSystemoneResponse(const QByteArray &resp)
{
    JueceSystemoneResult r;
    if (resp.isEmpty()) {
        r.desc = QStringLiteral("决策接口没返回内容");
        return r;
    }

    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(resp, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        r.desc = QStringLiteral("决策接口返回的不是 JSON：") + QString::fromUtf8(resp.left(160));
        return r;
    }

    const QJsonObject obj = doc.object();
    const QJsonObject ans = obj.value(QStringLiteral("answers")).toObject();
    if (!ans.isEmpty()) {
        const QJsonObject a = ans.value(QStringLiteral("reply")).toObject();
        const QString choice = a.value(QStringLiteral("choice")).toString();
        const double conf = a.value(QStringLiteral("confidence")).toDouble();
        r.ok = true;
        r.shouldReply = (choice == QLatin1String("reply"));
        r.desc = QStringLiteral("systemone %1（置信 %2）")
                     .arg(r.shouldReply ? QStringLiteral("接话") : QStringLiteral("不接"))
                     .arg(conf, 0, 'f', 2);
        return r;
    }

    // 没有 answers：把接口自己的报错原样带出来
    QString em;
    const QJsonValue ev = obj.value(QStringLiteral("error"));
    if (ev.isString())              em = ev.toString();
    else if (ev.isObject())         em = ev.toObject().value(QStringLiteral("message")).toString();
    // FastAPI 风格：{"detail": "..."}，参数校验失败时是 [{"msg": "..."}]
    const QJsonValue dv = obj.value(QStringLiteral("detail"));
    if (em.isEmpty()) {
        if (dv.isString()) {
            em = dv.toString();
        } else if (dv.isArray() && !dv.toArray().isEmpty()) {
            const QJsonValue d0 = dv.toArray().at(0);
            em = d0.isString() ? d0.toString()
                               : d0.toObject().value(QStringLiteral("msg")).toString();
        }
    }
    if (em.isEmpty())               em = obj.value(QStringLiteral("message")).toString();

    // 返回的是 chat/completions 的形状 → 这站只认 chat
    const bool looksChat = obj.value(QStringLiteral("choices")).isArray();
    if (em.isEmpty())               em = QString::fromUtf8(resp.left(200));

    r.desc = QStringLiteral("决策接口不可用：") + em;
    if (em.contains(QStringLiteral("task request failed"), Qt::CaseInsensitive)) {
        // 站点把上游的错全糊成这一句，按经验只有两个来源，直接把方向写进日志
        r.desc += QStringLiteral("（站点没给出原因，多为：model 名不是它支持决策的模型，"
                                 "或 state 超出了决策模型的上下文）");
    }
    r.unsupported = looksChat || systemoneLooksUnsupported(em);
    return r;
}

void AiWidget::markInterfaceApiKind(int ifaceIndex, int kind)
{
    if (ifaceIndex < 0) return;
    // 决策链跑在线程池线程，改数据和落盘都投回 GUI 线程做
    QMetaObject::invokeMethod(this, [this, ifaceIndex, kind]() {
        if (m_shuttingDown) return;
        if (ifaceIndex < 0 || ifaceIndex >= globalInterfaces.size()) return;
        if (globalInterfaces[ifaceIndex].apiKind == kind) return;
        globalInterfaces[ifaceIndex].apiKind = kind;
        saveToFile2();          // 探测一次 = 永久记住（data/model_config.json）
    }, Qt::AutoConnection);
}

void AiWidget::jueceSystemoneAsync(int modelIndex, const QJsonObject &context,
                                   std::function<void(const JueceSystemoneResult &)> cb)
{
    auto done = [cb](const JueceSystemoneResult &r) { if (cb) cb(r); };

    JueceSystemoneResult bad;
    if (modelIndex < 0 || modelIndex >= modelList.size()) {
        bad.desc = QStringLiteral("决策模型不存在");
        done(bad);
        return;
    }

    // 接口就是「模型自己绑定的那个」：按绑定的先后顺序，取第一个有 key 的。
    // 只跳过已经被探测成「只认 chat」的（apiKind==1，再发也是白发），
    // 不再按 apiKind 重排优先级 —— 那样等于替用户挑接口。
    // ⚠ 地址本身就是 /systemone 的接口不算「只认 chat」：apiKind 可能是以前探错的，
    //   地址才是事实（这种接口 chat 根本发不了，只能走 systemone）。
    int ifaceIndex = -1;
    for (int i : modelList.at(modelIndex).enabledInterfaceIndices) {
        if (i < 0 || i >= globalInterfaces.size()) continue;
        if (globalInterfaces.at(i).keys.isEmpty()) continue;
        if (globalInterfaces.at(i).apiKind == 1 && !isSystemoneUrl(globalInterfaces.at(i).url))
            continue;
        ifaceIndex = i;
        break;
    }
    if (ifaceIndex < 0) {
        bad.desc = QStringLiteral("模型没有可试 systemone 的接口");
        done(bad);
        return;
    }

    InterfaceData &iface = globalInterfaces[ifaceIndex];
    // 决策地址已经是 /systemone 的，格式必然是 2（别让 finish 又把它标成 1）
    const int kindBefore = isSystemoneUrl(iface.url) ? 2 : iface.apiKind;
    const QString key = iface.keys.at((iface.key_index++) % iface.keys.size()).key;
    // 用接口里配的地址本身，不再推导/拼候选
    const QString url = systemoneUrlFor(iface.url);
    if (url.isEmpty()) {
        bad.desc = QStringLiteral("决策接口地址不合法：") + iface.url;
        done(bad);
        return;
    }

    // 结果过一道手：探测出来的格式当场永久记下（成功 = 这接口认 systemone，
    // 明确不支持 = 只认 chat；网络抖动这种临时失败不动标记，下次还有机会）
    auto finish = [this, ifaceIndex, kindBefore, done](const JueceSystemoneResult &r) {
        if (r.ok) {
            if (kindBefore != 2) markInterfaceApiKind(ifaceIndex, 2);
        } else if (r.unsupported && kindBefore == 0) {
            markInterfaceApiKind(ifaceIndex, 1);
        }
        done(r);
    };

    QJsonObject replyQ;
    replyQ[QStringLiteral("type")] = QStringLiteral("choice");
    replyQ[QStringLiteral("instructions")] =
        QStringLiteral("这段对话是否有人叫我、提到我，或者内容与我的角色设定相关，需要我接话？");
    QJsonObject criteria;
    criteria[QStringLiteral("reply")] = QStringLiteral("有人叫我、提到我，或内容与我的设定相关，应该接话");
    criteria[QStringLiteral("skip")]  = QStringLiteral("只是别人在聊别的事，不需要我回复");
    replyQ[QStringLiteral("criteria")] = criteria;

    QJsonObject questions;
    questions[QStringLiteral("reply")] = replyQ;

    QJsonObject body;
    body[QStringLiteral("model")] = modelList.at(modelIndex).name;
    body[QStringLiteral("state")] = jueceStateText(context, kJueceStateMaxLen);
    body[QStringLiteral("questions")] = questions;

    // 排障用：把真正发出去的请求体和接口原始返回都打出来
    const QByteArray bodyBytes = QJsonDocument(body).toJson(QJsonDocument::Compact);
    // qDebug().noquote() << "[systemone] POST" << url
    //                    << "iface=" << ifaceIndex << iface.remark
    //                    << "model=" << body.value(QStringLiteral("model")).toString()
    //                    << "stateLen=" << body.value(QStringLiteral("state")).toString().size()
    //                    << "bodyBytes=" << bodyBytes.size()
    //                    << "(服务端硬限 1MiB)";
    // qDebug().noquote() << "[systemone] req =" << QString::fromUtf8(bodyBytes);

    // 只发这一发，地址就是接口里配的那个，不再换候选
    Ai_post3Async(url, key, body, 60000,
        [finish](const QByteArray &resp) {
            //qDebug().noquote() << "[systemone] resp =" << QString::fromUtf8(resp);
            finish(parseSystemoneResponse(resp));
        });

    // 地址就是 /systemone 却带着 apiKind==1（以前探错留下的），顺手改回 2。
    // 放在发出去之后做：这函数跑在线程池线程，改数据要投回 GUI 线程，
    // 别让它在上面读 iface.remark / iface.url 的时候插进来。
    if (isSystemoneUrl(iface.url) && iface.apiKind != 2)
        markInterfaceApiKind(ifaceIndex, 2);
}

void AiWidget::flushPendingMessages(const QString &openid,bool send)
{
    if (m_shuttingDown) return;   // 正在析构，别再碰任何成员

    // 本函数跑在线程池线程。绝不能持有 m_sessions 内部元素的引用跨异步边界：
    // 主线程（清理定时器 / 析构）随时可能 erase 掉这个会话，那个引用立刻变悬空，
    // 后面再写就是写已释放内存 —— 表现为别处 delete/stop 时莫名其妙崩。
    // 所以这里拷一份值，后面只用副本；要写回的字段走带锁的 setSessionProcessing。
    SessionContext session;
    {
        QMutexLocker lk(&m_sessionsMutex);
        session = m_sessions.value(openid);
        if (!send) {
            if (session.pendingMessages.isEmpty())
                return;
            if (m_sessions.contains(openid))
                m_sessions[openid].pendingMessages.clear();
        }
    }

    AccountInfo* info = session.accountInfo;
    if (!info) {
        setSessionProcessing(openid, false);
        return;
    }

    // 查找模型索引
    int model_index = -1;
    for (int i = 0; i < modelList.size(); ++i) {
        if (modelList[i].name == info->model) {
            model_index = i;
            break;
        }
    }
    if (model_index == -1) {
        setSessionProcessing(openid, false);
        return;
    }

    // 待处理消息已在上面锁内取走并清空，这里直接用副本（send=true 时不带历史消息）。
    // 后面走异步，回调期间主线程还会往 session.pendingMessages 里追加，
    // 所以只能用这份快照，不再碰会话里的 list。
    QList<PendingMessage> pendings;
    if (!send) pendings = session.pendingMessages;

    QJsonObject baseContext = buildBaseContext(session.accountInfo,session.groupId, openid,session.type,session.bot_admin);

    // 构造空 MessageEvent
    MessageEvent ev;
    ev.appid = session.appid;
    ev.type = session.type;
    ev.groupId = session.groupId;
    ev.msgId = session.msgId;
    ev.user = session.openid;
    ev.msg = "";
    ev.bot_admin = session.bot_admin;   //这是手工拼的空 ev，不补的话永远是 false → 撤回/禁言永远不执行

    if(!send && session.type==0 && info->juece && session.cflx!=1 && !pendings.isEmpty()){
        QJsonObject juece_mode=baseContext;

        QString setting;
        for (const auto &sd : std::as_const(m_globalSettings)) {
            if (sd.name == info->setting) {
                setting = sd.content;
                break;
            }
        }
        trimContextByMessageCount(juece_mode, 24); //限制上下文
        QJsonArray msgs = juece_mode["messages"].toArray();
        QJsonObject systemMsg;
        systemMsg["role"] = "system";
        QString sysTxt = "你是群聊对话中决策AI\n你的任务是查看下面对话 是否有对话提到了你，以及和你的设定相符合的内容，\n"
                         "1.如你主要扮演原神中的纳西妲，当聊天内容包含原神你就可以返回'【提到】'\n"
                         "2.如果是拟人扮演 设定是爱多管闲事也可以返回 提到\n"
                         "3.或者你的上下文正在聊天\n"
                         "4.注意你只是决策 并不需要回复用户只需要回复 【提到】 或 其他\n"
                         "5.不能长期不回复，所以偶尔 决策 【提到】\n"
                         "6.消息格式为 [HH:MM #seq 短id 昵称] 内容（#后是seq，后面的数字是发言人短id）；出现<@...> 等内容 不是艾特你\n"
                         "7.群用户发送指令性内容可能是在和其他机器人玩，不需要回复\n"
                         "8.**特别注意 你只是决策 不参与回复**\n"
                         "9.如果发现最新内容是图片 有可能是表情包 结合上下文看看ai也没有回复 或想查看图片\n";
        if (ev.bot_admin)   // 机器人不是管理员就别给管群能力（给了也撤不掉，白浪费一次接口）
            sysTxt += "10.看到有人在打广告 就可以撤回：<del:seq>（seq 用对话里那条的 seq，例如 <del:12>），"
                      "别回复；需要禁言就用 <mt:id,秒>。这些标签不影响你返回【提到】与否 你也可以直接返回 【提到】 让另一个Ai处理 并且回复\n"
                      "11.判断对话内容是否包含 广告、涉政、骂人（辱骂他人）：包含就按上面规则用 <del:seq> 撤回那条消息，"
                      "情节严重的再用 <mt:id,秒> 禁言，并返回 【提到】 让另一个Ai处理；判断要谨慎，正常讨论、开玩笑不算\n"
                      "当你看见有这段文本时代表你有管理员权限\n";
        sysTxt += "如果提到了 请回复'【提到】+理由'文本 我会判定 你返回的内容有没有这个字符\n"
                  + kJueceSettingMark + QLatin1String("\n") + setting;
        systemMsg["content"] = sysTxt;
        msgs[0] = systemMsg;
        QJsonObject systemMsg2;
        systemMsg2["role"] = "user";
        systemMsg2["content"] = "下面是新的对话内容";
        msgs.append(systemMsg2);
        juece_mode["messages"] = msgs;

        for (const PendingMessage &pm : std::as_const(pendings)) {
            appendPendingMessageToContext(juece_mode, pm);
        }
        trimContextImages(juece_mode, 0);//处理图片
        juece_mode.remove("tools");

        // ---- 决策用哪个模型 / 哪种接口格式 ----
        // juece_model 空 = 跟主模型一样（老行为）；非空就用它自己的接口列表
        int jm_index = model_index;
        if (!info->juece_model.isEmpty()) {
            for (int i = 0; i < modelList.size(); ++i) {
                if (modelList[i].name == info->juece_model) { jm_index = i; break; }
            }
        }
        // 有没有值得试 systemone 的接口：没被探测成「只认 chat」（1）的就算值得试
        // （2 = 已确认认 systemone，0 = 没探测过、这一发顺便探测），
        // 另外**地址本身就是 /systemone 的接口无条件算**（apiKind 可能是探错的，
        // 这种接口 chat 根本发不了，只能走 systemone）。
        // 全被探测成 chat 就不必再白试一发，直接走老链路。
        bool trySystemone = false;
        bool jmHasChatIface = false;      // 决策模型自己有没有能走 chat 的接口
        if (jm_index >= 0 && jm_index < modelList.size()) {
            for (int i : std::as_const(modelList[jm_index].enabledInterfaceIndices)) {
                if (i < 0 || i >= globalInterfaces.size()) continue;
                if (globalInterfaces[i].keys.isEmpty()) continue;
                const int k = globalInterfaces[i].apiKind;
                const bool sysUrl = isSystemoneUrl(globalInterfaces[i].url);
                if (sysUrl || k == 2 || k == 0) trySystemone = true;
                if (!sysUrl && k != 2) jmHasChatIface = true;
            }
        }

        // chat 回退用哪个模型的接口：决策模型要是指望不上（它绑的全是 /systemone 接口），
        // 拿它发 chat 请求只会被回 "does not accept the request field messages"，
        // 所以退回用主模型（model_index）问一遍。
        const int chatJueceIndex = jmHasChatIface ? jm_index : model_index;

        // 老链路：chat/completions + 提示词，回复里有【提到】就当成「要接话」
        auto runChatJuece = [this, openid, info, model_index, chatJueceIndex, juece_mode, baseContext, pendings, ev]() {
            setSessionProcessing(openid, true);
            Ai_postsAsync(MessageEvent(), chatJueceIndex, juece_mode, 180000,
                [this, openid, info, model_index, baseContext, pendings, ev](const QString &fh) {
                //qDebug() << "ai决策："<<fh << "|"<<ev.msg;
                    flushPendingMessagesTail(openid, info, model_index, baseContext,
                                             fh.contains("【提到】"), fh, pendings, ev);
                });
        };

        // 已经探测过、这接口只认 chat → 不用再试 systemone
        if (!trySystemone) {
            runChatJuece();
            return;
        }

        // 决策请求异步发出，本函数立即返回（不再占着线程池的 worker 干等）
        // 先占住 isProcessing，避免回调回来之前定时器又触发一轮
        setSessionProcessing(openid, true);
        // 接口是「已确认认 systemone」还是「第一次用、这一发就是探测」由 jueceSystemoneAsync 自己挑，
        // 探测结果也在它里面永久记下（成功记 2 / 明确不支持记 1）
        jueceSystemoneAsync(jm_index, juece_mode,
            [this, openid, info, model_index, baseContext, pendings, ev,
             runChatJuece](const JueceSystemoneResult &r) {
                if (m_shuttingDown) return;
                if (r.ok) {
                    // 注意：这里传的还是主模型的 model_index —— 决策只决定「回不回」，
                    // 真回复照旧用主模型
                    flushPendingMessagesTail(openid, info, model_index, baseContext,
                                             r.shouldReply, r.desc, pendings, ev);
                    return;
                }
                QString msg = QString("%1(%2) 决策回退 chat：%3").arg(info->Ai_nickname, openid, r.desc);
                AppendEventLog(msg,0xff);
                runChatJuece();
            });
        return;
    }

    flushPendingMessagesTail(openid, info, model_index, baseContext,
                             true, QString(), pendings, ev);
}

// ===== <del:N>（撤回，N = 日志 seq）/ <mt:短id,秒>（禁言）=====
// 标签一律从文本里删掉；只有机器人是管理员才真执行，不是就只删标签、剩下的内容照发。
// 回复正文和决策 AI 的输出都走这里（决策那条不发送正文，但同样能管群）。

// flushPendingMessages 的后半段：可能是紧跟在上面同步执行，也可能在决策请求的回调里执行
void AiWidget::flushPendingMessagesTail(const QString &openid, AccountInfo *info, int model_index,
                                       QJsonObject baseContext,
                                       bool juecejg, const QString &fh,
                                       const QList<PendingMessage> &pendings, const MessageEvent &ev)
{
    if (m_shuttingDown) return;   // 正在析构（本函数可能在回调线程执行）
    if (!info) return;

    // 决策 AI 也会输出 <del:N>/<mt:id,秒>（它不发送正文，所以只在这里执行标签、把标签从文本里删掉）
    const QString decText = runActTags(fh, ev, m_botClients.value(ev.appid), g_botdb.value(ev.appid));

    for (const PendingMessage &pm : pendings) {
        appendPendingMessageToContext(baseContext, pm);
    }

    // 图片转存必须在**任何**落库之前做完 —— 下面决策「没提到」的分支也会 aidb->put 存上下文。
    // 用户发的图 image_url 带的是 QQ 多媒体链接（rkey 10 分钟过期），不趁现在从本地缓存转存
    // 到 KG 图床，存进去的链接过一会儿就失效（模型服务拉取报 400）；而且库里存的就是过期链接。
    //
    // 清历史里残留的 data:image b64（早先版本写进库的）→ 解码落盘成路径，别让 b64 继续躺在 aidb 里。
    sanitizeB64ImagesInContext(baseContext);
    migrateImagesToKgCdn(baseContext);

    if(!juecejg) //决策没提到 直接返回
    {

        Message msg;
        QDateTime currentDateTime = QDateTime::currentDateTime();
        msg.timestamp = currentDateTime.toString("yyyy-MM-dd HH:mm:ss");
        msg.msg = QString("%1(%2) ai决策 不返回内容：%3").arg(info->Ai_nickname,openid,decText);
        logPage->onNewLogAdded(0,0,0,"",msg);

        baseContext.remove("tools");
        aidb->put(info->appid+":"+openid, QJsonDocument(baseContext).toJson(QJsonDocument::Compact));
        setSessionProcessing(openid, false);
        return;
    }
    trimContextImages(baseContext, 6);//处理图片
    trimToolResponses(baseContext, 5, 64);
    if(info->context_len<5)
        info->context_len=5;
    trimContextByMessageCount(baseContext, info->context_len); //限制上下文

    // 图片清洗（b64 落盘）、KG 图床转存已在函数开头、决策分支之前完成（两条落库路径都要覆盖）。

    // ⚠ b64 转换挪到「落库之后」（见下面）—— 以前（含 2026-12-13 那次调整）在落库前转，
    //   结果 aidb 里存的是 data:image/...;base64，数据库被撑爆。落库那份必须是干净的。

    setSessionProcessing(openid, true);

    // 向量记忆（私聊）：以前是往 system 消息尾巴上追加 —— 那等于每轮改一次系统提示词，
    // 整段历史跟着掉出缓存。现在只攒到 extraState 里，和「管理员权限 / 长期日志」一起挂到上下文末尾。
    QString extraState;
    if (ev.type==2 && info->xiangliang && !info->Embed_model.isEmpty()) {

        QString lastUserMsg;
        QJsonArray msgs = baseContext["messages"].toArray();
        for (int i = msgs.size() - 1; i >= 0; --i) {
            if (msgs[i].toObject()["role"].toString() == "user") {

                QJsonObject obj =msgs[i].toObject();
                QJsonArray arr=obj["content"].toArray();
                QJsonObject obj2 = arr.at(0).toObject();
                lastUserMsg = obj2["text"].toString();
                break;
            }
        }

        if (!lastUserMsg.isEmpty()) {
            int index=-1;
            QVector<double> queryVec;
            for (int i = 0; i < modelList.size(); ++i) {
                if (modelList[i].name == info->Embed_model) {
                    index = i;
                    break;
                }
            }
            if (index != -1) {
                for (int i : std::as_const(modelList[index].enabledInterfaceIndices)) {
                    if (globalInterfaces[i].keys.size() == 0) {
                        queryVec = getEmbedding(lastUserMsg,
                                                globalInterfaces[i].url,
                                                info->Embed_model,
                                                QString());
                    } else {
                        for (const auto &key : std::as_const(globalInterfaces[i].keys)) {
                            //if (!key.enabled) continue;
                            queryVec = getEmbedding(lastUserMsg,
                                                    globalInterfaces[i].url,
                                                    info->Embed_model,
                                                    key.key);
                            if (!queryVec.isEmpty()) break;
                        }
                    }
                    if (!queryVec.isEmpty()) break;
                }
            }

            // 取一份 memory 的共享副本（本函数在回调线程）：主线程就算清理了会话，
            // 这里还持有一份引用，对象不会中途被 delete。
            QSharedPointer<VectorMemory> mem;
            {
                QMutexLocker lk(&m_sessionsMutex);
                if (m_sessions.contains(openid))
                    mem = m_sessions[openid].memory;
            }

            if (mem && !queryVec.isEmpty()) {

                std::vector<float> queryFloatVec(queryVec.begin(), queryVec.end());
                auto results = mem->search(queryFloatVec, 3); // 取3条最相似的

                if (!results.empty()) {

                    QString memoryText = "【用户历史信息】\n";
                    for (const auto &[id, score] : results) {

                        std::string meta = mem->getMetadata(id);
                        if (!meta.empty()) {
                            memoryText += "- " + QString::fromStdString(meta) + "\n";
                        }
                    }
                    qDebug() <<"向量读取 "<< memoryText;

                    // 不再动 system 消息，整段交给末尾状态块
                    extraState = memoryText;
                }
            }
        }
    }

    // ---- 易变内容挂到最末尾（系统提示词保持逐字不变，前缀缓存才命中）----
    // 状态块只进本次请求，不进历史（否则一轮轮叠加）。
    // 「管理员权限」只给用拟人人设的（自定义提示词的模式以前就没这段，别突然给它撤群能力）。
    bool personaMode = false;
    {
        const QJsonArray _m = baseContext["messages"].toArray();
        if (!_m.isEmpty() && _m[0].toObject()["role"].toString() == QLatin1String("system"))
            personaMode = _m[0].toObject()["content"].toString().contains(QLatin1String("<system_instructions>"));
    }
    injectVolatileState(baseContext, buildVolatileState(info, ev.bot_admin && personaMode, extraState));

    // 本次请求的「已入上下文」基线条数：onAsyncReply 以它为界，只补齐请求期间新增的消息。
    // 必须在 appendPendingMessageToContext 之后取 —— 待发的用户消息在这一步才进上下文。
    // 取的是**含状态块**的条数，落库的是**剥掉状态块**的副本：剥完若少了一条（上下文里本来
    // 没有 user 消息、状态块自己顶了一条），那一条正好落在基线下，回调里不会被当成新增补进历史。
    const int savedMsgCount = baseContext["messages"].toArray().size();

    aidb->put(info->appid+":"+openid,
              QJsonDocument(stripVolatileState(baseContext)).toJson(QJsonDocument::Compact));

    // 落库之后才转 b64（只影响下面的请求副本 ctxPtr）：
    //   - 带 http 链接的图（新消息）：convertContextImagesToBase64 只认「本地路径且文件存在」，不动它 → 请求里直接是链接，没有 b64；
    //   - 只剩本地路径的老图（历史遗留，已由上面 sanitize 落盘）：这里临时转 b64 让模型看得见，不落库。
    convertContextImagesToBase64(baseContext);

    int timeoutMs = 180000;
    // 异步请求：发出后立即返回，worker 线程被放回去干别的活。
    // ctxPtr 全程共享，请求过程中追加的 AI 回复/工具结果会写进它，
    // 回调里原样交给 onAsyncReply 存上下文（和同步版传引用等价）。
    auto ctxPtr = std::make_shared<QJsonObject>(baseContext);
    Ai_postsAsyncCore(ev, model_index, ctxPtr, timeoutMs,
        [this, openid, ev, ctxPtr, savedMsgCount, info](const QString &reply2) {

            QString reply = reply2;

            emit asyncReplyReceived(openid, reply, *ctxPtr, savedMsgCount);
            if(reply2=="...") return; //在 信号 后返回
            if(reply.startsWith("【err】") && (ev.bitmap & BIT_Ainiren)){
                AppendEventLog("【ai请求错误】："+reply);
                return;
            }
            QQBotClient *bot = m_botClients.value(ev.appid);
            if (!bot) return;
            BotDB *db = g_botdb.value(ev.appid);
            fixImgPath(reply, info->appid);         // 路径已带目录的不再加 image/<appid>/ 前缀

            QStringList atlist = takeAllTextMiddle(reply,"<@",">",false);//将短id转 unid
            if(atlist.size()!=0 && db)
            {
                for( auto &uid : atlist)
                {
                    QString user;
                    db->getOpenIdBySeqId(uid.toInt(),user);
                    if(user.isEmpty())
                    {
                        reply.remove("<@"+uid+">");
                    }else
                        reply.replace("<@"+uid+">","<@"+user+">") ;
                }
            }

            applySeqTag(reply, ev);

            // 撤回 <del:N> / 禁言 <mt:短id,秒>（标签删掉；不是管理员就只删标签不执行）
            reply = runActTags(reply, ev, bot, db);

            QStringList text = splitReplySegments(reply);   // 太短的段已经并到下一条了

            // 串行发送：上一条的回调回来了再发下一条（原来是一次性全发出去，长回复会乱序）。
            // 失败降级顺序和同步版一致：
            //   attempt0 带引用(ev.msgId) → attempt1 去掉引用 → attempt2 主动消息(仅 type==2 且原本无 msgId)
            // botSafe 用 QPointer：回调要等一个网络往返，中间机器人可能被删/切换，裸指针会变野指针。
            const bool isw = (ev.type == 2 && ev.msgId.isEmpty());
            QPointer<QQBotClient> botSafe(bot);
            auto texts = std::make_shared<QStringList>(text);
            auto sendStep = std::make_shared<AsyncStep>();

            sendStep->fn = [botSafe, ev, texts, isw]
                (const AsyncStepPtr &self, int i, int attempt) {

                if (!botSafe) return;                       // 机器人已失效，整链结束

                while (i < texts->size() && texts->at(i).trimmed().isEmpty()) ++i;
                if (i >= texts->size()) return;             // 全部发完

                QString t     = texts->at(i).trimmed();

                QString msgid = (attempt == 0) ? ev.msgId : QString();
                int wake      = (attempt == 2) ? 1 : 0;


                botSafe->send_msgAsync(ev.type, ev.groupId, "[Ai系统]", t, msgid, wake, false, 0, false,
                    [self, i, attempt, isw](const QString &rsp, QNetworkReply::NetworkError) {

                        if (rsp.contains("\"id\"")) {       // 这条发成功了，发下一条
                            self->fn(self, i + 1, 0);
                            return;
                        }
                        if (attempt == 0)                   // 带引用失败 → 去掉引用重试
                            self->fn(self, i, 1);
                        else if (attempt == 1 && isw)       // 还失败 → 主动消息
                            self->fn(self, i, 2);
                        else                                // 放弃这条，继续下一条
                            self->fn(self, i + 1, 0);
                    });
            };
            sendStep->fn(sendStep, 0, 0);
        });
}

