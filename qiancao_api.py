# -*- coding: utf-8 -*-
"""纯白铃 · 外部控制客户端（WebSocket + HTTP 二合一）

        ⚠ 和 qiancao_sdk.py 不是一回事：
          qiancao_sdk.py 是**插件进程内**的 SDK（跑在框架的 Python 里，靠 qq_api 模块回框架）；
          本文件是**外部进程**用的客户端 —— 任何 py 脚本 / 自动化工具 / 别的语言照抄协议都行，
          连上本机 WebSocket 就能发消息、加载/卸载插件、装市场插件。

────────────────────────────────────────────────────────────────
一、最省事的用法（本机免 token，端口自动从 data/config.json 读）

    from qiancao_api import Qiancao

    qc = Qiancao()                       # 自动找 config.json，连 127.0.0.1
    print(qc.plugin_list())              # 已装插件
    qc.plugin_enable("纯白世界")          # 启用（参数可以是 name / id / uuid / path / index）
    qc.plugin_uninstall("纯白世界")       # 从框架卸载（不删磁盘文件）
    qc.plugin_load(r"plugin\\我的插件.dll")  # 按路径加载，类型自动识别 DLL / Python / JS
    qc.send_msg(appid=123456, group="群openid", text="你好")

    # 需要真实群/账号数据时
    for bot in qc.bot_list():
        print(bot["appid"], bot.get("name"), bot.get("online"))

────────────────────────────────────────────────────────────────
二、命令行（不用写代码）

    python qiancao_api.py plugins                 # 列插件
    python qiancao_api.py enable 纯白世界
    python qiancao_api.py disable 纯白世界
    python qiancao_api.py reload 纯白世界
    python qiancao_api.py uninstall 纯白世界
    python qiancao_api.py load "plugin/xxx.dll"
    python qiancao_api.py scan                    # 扫描可加载的插件
    python qiancao_api.py market                  # 插件市场列表
    python qiancao_api.py install 纯白世界         # 从市场装（只需名字）
    python qiancao_api.py bots
    python qiancao_api.py login 123456 / logout 123456
    python qiancao_api.py groups / logs
    python qiancao_api.py send --appid 123456 --group "xxx" --text "你好"
    python qiancao_api.py call <action> '<params json>'   # 任意 action 兜底
    python qiancao_api.py info                    # 系统概览

    端口不是默认、或跑在别的机器上时：
        python qiancao_api.py --port 5566 --host 192.168.1.10 --token xxxx plugins

────────────────────────────────────────────────────────────────
三、依赖

    只用标准库（socket / ssl / struct / threading / urllib）—— WebSocket 协议在这里
    自带实现，不用 pip install websockets。Python 3.7+。

────────────────────────────────────────────────────────────────
四、协议要点（想用别的语言实现时照这个抄）

    WS  地址  ws://127.0.0.1:<webws_p>/?token=<ws_token>
         请求  {"action": "动作名", "reqId": "任意唯一串", "params": {...}}
         回包  {"cmd": "动作名", "success": true/false, "data": ..., "msg": "...", "reqId": 原样带回}
         事件  {"type": "newMessage"/"onlineCount", "data": {...}}   ← 没有 reqId
         注意  installPlugin 会先推多条 {"progress": true, ...} 过程消息（同一个 reqId），
               最后一条不带 progress 才是结果。
    本机 127.0.0.1 / ::1 连 WS **不需要 token**（network/websocketserver.cpp 里已放行）；
         局域网 IP 仍然要 token（token 每次启动随机生成，见「设置 → 复制聊天室链接」）。

    HTTP 端口 http://127.0.0.1:<webhook_p>
         GET  /?path=<绝对路径>              读图片 / 文件
         POST /upload                        multipart 上传，回 {"url","hash"}
         POST /upload_by_path                {"path": "本地路径"}，仅本机可调
         POST /webhook/<appid>/<secret>      QQ 官方 webhook（一般不用手动调）
"""

from __future__ import annotations

import argparse
import base64
import glob
import json
import os
import queue
import random
import socket
import ssl
import string
import struct
import sys
import threading
import time
import urllib.parse
import urllib.request
import uuid

__all__ = ["Qiancao", "QiancaoError", "connect"]

DEFAULT_HOST = "127.0.0.1"
# 端口在 data/config.json 里：webws_p = WebSocket 端口，webhook_p = HTTP(WebUI/图床) 端口
CFG_WS_KEY = "webws_p"
CFG_HTTP_KEY = "webhook_p"


class QiancaoError(Exception):
    """连接失败 / 超时 / 服务端返回 success=false（strict 模式）时抛这个。"""


# ---------------------------------------------------------------- 配置发现
def _search_roots():
    """找 data/config.json 的候选目录：当前目录、本文件目录，以及它们往上最多 3 层。

    框架的 config.json 是相对**可执行文件目录**的 data/config.json；把本文件放在
    项目根目录、被人从任意目录 import 时，靠这条路径链也能找到。
    """
    seen, out = set(), []

    def push(p):
        if p and p not in seen and os.path.isdir(p):
            seen.add(p)
            out.append(p)

    for base in (os.getcwd(), os.path.dirname(os.path.abspath(__file__))):
        push(base)
        p = base
        for _ in range(3):
            p = os.path.dirname(p)
            push(p)
    return out


def find_config_path(start_dir: str = "") -> str:
    """返回找到的 data/config.json 绝对路径，找不到就返回空串。"""
    roots = [start_dir] if start_dir else _search_roots()
    for root in roots:
        for rel in ("data/config.json", "config.json"):
            p = os.path.join(root, rel)
            if os.path.isfile(p):
                return os.path.abspath(p)
    # 开发期特例：源码根目录下没有 data/，真正在用的配置在 build/<kit>/data/config.json，
    # 挑修改时间最新的那一个（刚跑过的那个构建）。
    hits = []
    for root in roots:
        hits.extend(glob.glob(os.path.join(root, "build", "*", "data", "config.json")))
    hits = [p for p in hits if os.path.isfile(p)]
    if hits:
        return os.path.abspath(max(hits, key=os.path.getmtime))
    return ""


def load_config(start_dir: str = "") -> dict:
    p = find_config_path(start_dir)
    if not p:
        return {}
    try:
        with open(p, "r", encoding="utf-8") as f:
            data = json.load(f)
        data["__path__"] = p
        return data if isinstance(data, dict) else {}
    except Exception:
        return {}


def _as_int(v, default=0):
    try:
        return int(v)
    except (TypeError, ValueError):
        return default


# ---------------------------------------------------------------- WebSocket 客户端
class _WSConn:
    """最小可用的 RFC6455 客户端：文本帧 + ping/pong + close。

    没有用第三方库是刻意的：框架自带 Python 环境的 site-packages 不一定有
    websockets，而这个文件要能被「随手拷到任何机器上跑」。
    """

    def __init__(self, host, port, path="/", ssl_on=False, timeout=30.0):
        self.host = host
        self.port = port
        self.path = path or "/"
        self.ssl_on = ssl_on
        self.timeout = timeout
        self._sock = None
        self._buf = b""
        self._send_lock = threading.Lock()
        self._closed = False

    # ---- 连接 / 握手 ----
    def connect(self):
        raw = socket.create_connection((self.host, self.port), timeout=self.timeout)
        raw.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        if self.ssl_on:
            ctx = ssl.create_default_context()
            ctx.check_hostname = False
            ctx.verify_mode = ssl.CERT_NONE
            raw = ctx.wrap_socket(raw, server_hostname=self.host)
        self._sock = raw
        # 握手：本机不需要 token，path 里不带也行；带了也不会错
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        req = (
            "GET %s HTTP/1.1\r\n"
            "Host: %s:%d\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Key: %s\r\n"
            "Sec-WebSocket-Version: 13\r\n"
            "\r\n"
        ) % (self.path, self.host, self.port, key)
        raw.sendall(req.encode("latin-1"))

        buf = b""
        while b"\r\n\r\n" not in buf:
            chunk = raw.recv(4096)
            if not chunk:
                raise QiancaoError("WebSocket 握手时连接被关闭（端口是否对？服务是否已启动？）")
            buf += chunk
        head, _, rest = buf.partition(b"\r\n\r\n")
        status_line = head.split(b"\r\n")[0].decode("latin-1", "replace")
        if " 101" not in status_line:
            raise QiancaoError("WebSocket 握手失败：%s（token 错误或端口不是 WS 端口）" % status_line)
        self._buf = rest
        # 握手用 connect 的超时，之后必须切成阻塞：读线程可能空闲几分钟，
        # 带着 30 秒超时会在没有消息时把读线程踢死，连接就废了。
        self._sock.settimeout(None)
        return self

    @property
    def closed(self):
        return self._closed

    # ---- 帧收发 ----
    def _recv_exact(self, n: int) -> bytes:
        while len(self._buf) < n:
            chunk = self._sock.recv(max(4096, n - len(self._buf)))
            if not chunk:
                raise ConnectionError("WebSocket 连接已断开")
            self._buf += chunk
        out, self._buf = self._buf[:n], self._buf[n:]
        return out

    def _send_frame(self, opcode: int, payload: bytes):
        if self._sock is None:
            raise QiancaoError("WebSocket 未连接")
        mask = os.urandom(4)
        n = len(payload)
        head = bytearray([0x80 | opcode])
        if n < 126:
            head.append(0x80 | n)
        elif n < 65536:
            head.append(0x80 | 126)
            head += struct.pack("!H", n)
        else:
            head.append(0x80 | 127)
            head += struct.pack("!Q", n)
        # 客户端帧必须加掩码；大数据量时用 int 异或比逐字节快很多
        if n:
            m = int.from_bytes(mask * (n // 4) + mask[: n % 4], "big")
            masked = (int.from_bytes(payload, "big") ^ m).to_bytes(n, "big")
        else:
            masked = b""
        with self._send_lock:
            self._sock.sendall(bytes(head) + mask + masked)

    def send_text(self, text: str):
        self._send_frame(0x1, text.encode("utf-8"))

    def recv_message(self):
        """阻塞读一条**完整**文本消息（自动拼接分片、自动回 pong）。"""
        chunks = []
        while True:
            b0, b1 = self._recv_exact(2)
            fin = bool(b0 & 0x80)
            opcode = b0 & 0x0F
            masked = bool(b1 & 0x80)
            length = b1 & 0x7F
            if length == 126:
                length = struct.unpack("!H", self._recv_exact(2))[0]
            elif length == 127:
                length = struct.unpack("!Q", self._recv_exact(8))[0]
            mask = self._recv_exact(4) if masked else b""
            payload = self._recv_exact(length) if length else b""
            if mask and length:
                m = int.from_bytes(mask * (length // 4) + mask[: length % 4], "big")
                payload = (int.from_bytes(payload, "big") ^ m).to_bytes(length, "big")

            if opcode == 0x8:                      # close
                raise ConnectionError("服务端关闭了 WebSocket")
            if opcode == 0x9:                      # ping → pong
                self._send_frame(0xA, payload)
                continue
            if opcode == 0xA:                      # pong
                continue
            if opcode in (0x1, 0x0):               # text / continuation
                chunks.append(payload)
                if fin:
                    return b"".join(chunks).decode("utf-8", "replace")
                continue
            if opcode == 0x2:                      # 二进制帧：本协议不用，丢掉
                if fin:
                    return payload.decode("utf-8", "replace")
                continue

    def close(self):
        if self._closed:
            return
        self._closed = True
        try:
            self._send_frame(0x8, b"\x03\xe8")      # 1000 = normal closure
        except Exception:
            pass
        try:
            # 先 shutdown 再 close：读线程正阻塞在 recv 上，光 close 在部分平台上
            # 不会立刻把它叫醒（Windows 上 close 会，但要保证两端都能退出）。
            self._sock.shutdown(socket.SHUT_RDWR)
        except Exception:
            pass
        try:
            self._sock.close()
        except Exception:
            pass


# ---------------------------------------------------------------- 主类
class Qiancao:
    """纯白铃外部控制客户端。

    参数全部可省：不给端口就自己从 data/config.json 读，连 127.0.0.1。
    第一次调用任何接口时才真正建立 WebSocket（`auto_connect`）。

    :param host:     服务地址，默认 127.0.0.1
    :param ws_port:  WebSocket 端口（默认读 config 的 webws_p）
    :param http_port:HTTP 端口（默认读 config 的 webhook_p）
    :param token:    WS token。**本机 127.0.0.1 可留空**（服务端已对本机放行）
    :param ssl_on:   WS/HTTP 是否走 TLS（设置里开了 SSL 才需要）
    :param strict:   True（默认）= 服务端 success=false 时抛 QiancaoError；
                     False = 原样返回 dict，自己判断
    :param timeout:  单次请求超时秒数（默认 30；装插件这类走 install 的超时更长）
    """

    def __init__(self, host=DEFAULT_HOST, ws_port=None, http_port=None,
                 token="", ssl_on=None, strict=True, timeout=30.0,
                 auto_connect=True, start_dir=""):
        cfg = load_config(start_dir)
        self.host = host or DEFAULT_HOST
        self.ws_port = _as_int(ws_port if ws_port is not None else cfg.get(CFG_WS_KEY), 0)
        self.http_port = _as_int(http_port if http_port is not None else cfg.get(CFG_HTTP_KEY), 0)
        self.token = token or ""
        self.ssl_on = bool(cfg.get("SSL", False)) if ssl_on is None else bool(ssl_on)
        self.strict = strict
        self.timeout = float(timeout)
        self.config_path = cfg.get("__path__", "")

        self._conn: _WSConn = None
        self._reader = None
        self._lock = threading.Lock()          # 保护 _pending
        self._pending = {}                     # reqId -> {"event", "result", "progress"}
        self._events = queue.Queue(maxsize=1000)
        self.on_event = None                   # 可选：def handler(msg: dict)
        self.on_progress = None                # 可选：全局进度回调（installPlugin 的日志）

        if not self.ws_port and auto_connect:
            raise QiancaoError(
                "没找到 WebSocket 端口：请先启动纯白铃，或用 ws_port= 明确指定。\n"
                "（端口在 data/config.json 的 %s 字段，也可以在 设置 → WebUI 端口 里看）" % CFG_WS_KEY
            )
        if auto_connect:
            self.connect()

    # ---------- 连接管理 ----------
    def connect(self):
        if self._conn is not None and not self._conn.closed:
            return self
        if not self.ws_port:
            raise QiancaoError(
                "没找到 WebSocket 端口：请先启动纯白铃，或用 ws_port= 明确指定。\n"
                "（端口在 data/config.json 的 %s 字段，也可以在 设置 → WebUI 端口 里看）" % CFG_WS_KEY
            )
        path = "/"
        if self.token:
            path += "?token=" + urllib.parse.quote(self.token, safe="")
        conn = _WSConn(self.host, self.ws_port, path, self.ssl_on, self.timeout).connect()
        self._conn = conn
        self._reader = threading.Thread(target=self._read_loop, name="qiancao-ws", daemon=True)
        self._reader.start()
        return self

    def close(self):
        if self._conn is not None:
            self._conn.close()
        with self._lock:
            for w in self._pending.values():
                w["event"].set()
        self._conn = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def _read_loop(self):
        conn = self._conn
        while True:
            if conn is None:
                return
            try:
                raw = conn.recv_message()
            except Exception:
                break
            try:
                msg = json.loads(raw)
            except Exception:
                continue
            if isinstance(msg, dict):
                self._dispatch(msg)
        # 连接断了：先把还挂着的人叫醒（免得干等到超时），再把这个死连接丢掉，
        # 下一次 request 会自动重连 —— 否则 send 能成功但永远等不到回包。
        with self._lock:
            for w in self._pending.values():
                w["event"].set()
        if self._conn is conn:
            self._hard_reset()

    def _dispatch(self, msg: dict):
        req_id = msg.get("reqId") or ""
        if req_id:
            with self._lock:
                waiter = self._pending.get(req_id)
            if waiter is not None:
                if msg.get("progress"):
                    cb = waiter.get("progress") or self.on_progress
                    if cb:
                        try:
                            cb(msg)
                        except Exception:
                            pass
                    return
                waiter["result"] = msg
                waiter["event"].set()
                return
        # 没有 reqId（或没人认领）→ 事件：newMessage / onlineCount
        if self.on_event:
            try:
                self.on_event(msg)
            except Exception:
                pass
        try:
            self._events.put_nowait(msg)
        except queue.Full:
            try:
                self._events.get_nowait()
                self._events.put_nowait(msg)
            except Exception:
                pass

    def next_event(self, timeout=None) -> dict:
        """阻塞取一条事件（newMessage / onlineCount）。超时抛 queue.Empty。"""
        return self._events.get(timeout=timeout)

    # ---------- 通用请求 ----------
    def request(self, action: str, params: dict = None, timeout: float = None, _progress=None) -> dict:
        """发一条原始请求，返回回包 dict（**不做 success 判断**）。

        :param action: 动作名，见 webuiadmin.cpp 的 webuiAdminHandle / websocketserver.cpp
        :param params: 参数对象
        :return: {"cmd":..., "success":..., "data":..., "msg":..., "reqId":...}
        """
        self.connect()
        req_id = "py_%d_%s" % (int(time.time() * 1000),
                               "".join(random.choices(string.ascii_lowercase + string.digits, k=6)))
        waiter = {"event": threading.Event(), "result": None, "progress": _progress}
        with self._lock:
            self._pending[req_id] = waiter
        payload = {"action": action, "reqId": req_id, "params": params or {}}
        text = json.dumps(payload, ensure_ascii=False)
        try:
            try:
                self._conn.send_text(text)
            except Exception:
                # 服务重启 / 被服务端踢掉（空闲回收）：重连一次再发
                self._hard_reset()
                self.connect()
                self._conn.send_text(text)
            if not waiter["event"].wait(self.timeout if timeout is None else timeout):
                raise QiancaoError("请求超时（%s 秒）：%s" % (timeout or self.timeout, action))
            if waiter["result"] is None:
                raise QiancaoError("连接已断开：%s" % action)
            return waiter["result"]
        finally:
            with self._lock:
                self._pending.pop(req_id, None)

    def _hard_reset(self):
        """把当前连接彻底丢掉（下次 request 会自动重连）。"""
        conn, self._conn = self._conn, None
        if conn is not None:
            try:
                conn.close()
            except Exception:
                pass

    def call(self, action: str, params: dict = None, timeout: float = None) -> dict:
        """同 request，但 strict 模式下 success=false 会抛 QiancaoError（带服务端 msg）。"""
        res = self.request(action, params, timeout)
        if self.strict and not res.get("success", False):
            raise QiancaoError("%s 失败：%s" % (action, res.get("msg") or res.get("error") or res))
        return res

    @staticmethod
    def data_of(res: dict, default=None):
        """取回包里的 data，缺失时给默认值 —— 省得每处都写 .get("data")。"""
        return res.get("data", default)

    # ---------- 系统 ----------
    def sys_info(self) -> dict:
        """概览：内存、在线账号数、插件数等。"""
        return self.data_of(self.call("getSysInfo"), {})

    def logs(self, type_=0, count=100, offset=0) -> list:
        """读运行日志（type 0-4 对应 g_logdb 各库，0 一般是全部/群聊）。"""
        res = self.call("getLogs", {"type": type_, "count": count, "offset": offset})
        return res.get("data", [])

    # ---------- 账号 / Bot ----------
    def bot_list(self) -> list:
        """机器人列表：[{appid, name, qq, avatarPath, online, ...}]。"""
        res = self.call("getBotList")
        data = res.get("data")
        if isinstance(data, str):
            try:
                data = json.loads(data)
            except Exception:
                data = []
        return data or []

    def accounts(self, with_secret=False) -> list:
        """账号列表。with_secret=True 才带 secret（默认不带，免得密钥进日志）。"""
        return self.data_of(self.call("getAccountList", {"withSecret": bool(with_secret)}), []) or []

    def add_bot(self, appid: int, secret: str, type_=0, markdown=None, ws_intents=0) -> dict:
        """新增 / 编辑账号。

        :param secret: 机器人密钥（QQ 开放平台那个）
        :param type_:  消息类型（0 = 常规文本/群，具体与账号卡片一致）
        :param markdown: None = 不改；True/False = 强制设置
        """
        p = {"appid": appid, "secret": secret, "type": type_, "wsIntents": ws_intents or 0}
        if markdown is not None:
            p["markdown"] = bool(markdown)
        return self.call("addbot", p)

    def delete_bot(self, appid: int) -> dict:
        return self.call("deletebot", {"appid": appid})

    def login_bot(self, appid: int, wait=8.0) -> dict:
        """登录机器人。服务端最多等 5 秒再看结果，这里默认给 8 秒余量。"""
        return self.call("loginbot", {"appid": appid}, timeout=wait)

    def logout_bot(self, appid: int) -> dict:
        return self.call("logoutbot", {"appid": appid})

    def qr_login_start(self) -> dict:
        """取扫码登录二维码（返回里通常有 base64 图片 / 链接）。"""
        return self.data_of(self.call("qrLoginStart"), {})

    def qr_login_check(self, **params) -> dict:
        return self.data_of(self.call("qrLoginCheck", params), {})

    def qr_login_cancel(self) -> dict:
        return self.call("qrLoginCancel")

    # ---------- 插件 ----------
    def plugin_list(self) -> list:
        """已装插件列表。每项含 id / name / path / type / enabled / disabledAccounts 等。"""
        return self.data_of(self.call("getPluginList"), []) or []

    def find_plugin(self, key) -> dict:
        """按 name / id / uuid / path / index 在列表里找一条，找不到返回 {}。

        插件接口的 key 这几个字段服务端都认（见 webuiadmin.cpp resolvePluginIndex），
        所以直接把 key 传下去就行，这里只是为了方便你本地取信息。
        """
        items = self.plugin_list()
        if isinstance(key, int):
            return items[key] if 0 <= key < len(items) else {}
        k = str(key)
        for p in items:
            if k in (str(p.get("id")), str(p.get("name")),
                     str(p.get("uuid")), str(p.get("path"))):
                return p
        return {}

    @staticmethod
    def _plugin_ref(key) -> dict:
        """把 key 变成服务端认的参数：int → index，其它 → id（服务端拿 id 去比
        name / id / uuid / path 四个字段，见 resolvePluginIndex）。"""
        if isinstance(key, int):
            return {"index": key}
        return {"id": str(key)}

    def plugin_enable(self, key, enabled=True) -> dict:
        """整体启用 / 禁用插件（key = name / id / uuid / path / index）。"""
        p = self._plugin_ref(key)
        p["enabled"] = bool(enabled)
        return self.call("setPluginEnabled", p)

    def plugin_disable(self, key) -> dict:
        return self.plugin_enable(key, False)

    def plugin_account(self, key, appid: int, enabled=True) -> dict:
        """只对某个账号启用 / 禁用插件（enabled=False 会把 appid 加进黑名单）。"""
        p = self._plugin_ref(key)
        p.update({"appid": appid, "enabled": bool(enabled)})
        return self.call("setPluginAccount", p)

    def plugin_reload(self, key) -> dict:
        """重载插件（= 用同一个文件再加载一遍，插件自己的 on_reload 会跑）。"""
        return self.call("reloadPlugin", self._plugin_ref(key))

    def plugin_uninstall(self, key) -> dict:
        """从框架卸载（uninstall_Plugin2：不弹窗、**不删磁盘文件**）。"""
        return self.call("uninstallPlugin", self._plugin_ref(key))

    def plugin_scan(self) -> dict:
        """扫描 plugin/ 与 plugins/ 下所有可加载的插件：{"candidates":[...], "baseDir":"..."}。"""
        return self.data_of(self.call("scanPluginFiles"), {}) or {}

    def plugin_load(self, path: str) -> dict:
        """按路径加载插件，类型自动识别：.dll/.so/.dylib = 原生，目录含 main.py/main.js = 脚本。

        路径写相对路径时是**相对框架进程的工作目录**（一般是 exe 目录），不是相对本脚本。
        """
        return self.data_of(self.call("loadPluginFile", {"path": path}), {}) or {}

    # ---------- 插件市场 ----------
    def market_list(self) -> list:
        """插件市场列表（框架去拉 gitee 的 PluginList.json）。"""
        return self.data_of(self.call("getPluginMarket", timeout=45), []) or []

    def market_install(self, name=None, download_url=None, type_=None, id_=None,
                       index=None, on_progress=None, timeout=600.0) -> dict:
        """从市场安装插件：下载 → 解压到 plugins/<名字>/ → 加载。

        :param name: 市场里的插件名；只给名字时会自己查市场列表补 downloadUrl/type/id/index
        :param on_progress: def cb(msg: dict)，会收到 {"stage","percent","log",...} 过程消息
        :param timeout: 装依赖（pip/npm）可能几分钟，默认 10 分钟
        """
        p = {}
        if name:
            p["name"] = name
        if download_url:
            p["downloadUrl"] = download_url
        if type_:
            p["type"] = type_
        if id_:
            p["id"] = id_
        if index:
            p["index"] = index

        # 只给了名字 → 先从市场列表补全，否则服务端会报「缺少 downloadUrl」
        if not p.get("downloadUrl"):
            items = self.market_list()
            hit = None
            for it in items:
                if name and (it.get("name") == name or it.get("id") == name):
                    hit = it
                    break
            if hit is None:
                raise QiancaoError("市场里没有找到插件：%s" % name)
            p["name"] = p.get("name") or hit.get("name")
            p["downloadUrl"] = hit.get("downloadUrl", "")
            p["type"] = p.get("type") or hit.get("type", "")
            p["id"] = p.get("id") or hit.get("id", "")
            if not p.get("index"):
                p["index"] = hit.get("index", "")

        res = self.request("installPlugin", p, timeout=timeout,
                           _progress=on_progress or self.on_progress)
        if self.strict and not res.get("success", False):
            raise QiancaoError("installPlugin 失败：%s" % (res.get("msg") or res))
        return res

    # ---------- 消息 ----------
    def groups(self, type_=0) -> list:
        """会话列表。

        type: 0 = 群列表（默认）；1-4 = 对应日志库的最近会话；5 = 最近对话。
        """
        return self.data_of(self.call("getGroupList", {"type": type_}), []) or []

    def recent_messages(self, appid: int, group: str, type_=1,
                        count=50, offset=0) -> list:
        """拉聊天记录。

        :param type_: 1=群聊 2=频道 3=私聊 4=频道私聊（对应 g_logdb 下标）
        :param group: 群号 / 私聊对方的 openid
        :param offset: 0 = 从最新往前；也可传某条 seq 作为起点
        """
        res = self.call("getRecentMessages", {
            "appid": appid, "groupId": group, "type": type_,
            "count": count, "offset": offset,
        })
        return res.get("data", []) or []

    def send_msg(self, appid: int, group: str, text: str, type_=1,
                 msgid: str = "", markdown=0, file_data=None) -> dict:
        """发消息（群 / 频道 / 私聊都走这里）。

        :param type_: **和 WebUI 一样是 1 基**：1=群聊 2=频道 3=私聊 4=频道私聊
                      （服务端会把 >0 的值 -1 再投给框架，别自己再换算）
        :param msgid: 被动回复要带腾讯下发的 msgid；主动发留空
        :param markdown: 1 = 按 markdown 发送（账号开了 markdown 才有意义）
        :param file_data: base64 字符串或列表；正文里要用 [image]/[file]/[audio]/[video]
                          标记占位，服务端会把它们落盘成 tmp/ 下的文件再替换成路径。

        ⚠ 服务端在**后台线程**里发送，回包 success=true 表示「已受理」，不代表 QQ 那边送达。
        """
        p = {"appid": appid, "groupId": group, "text": text, "type": type_, "markdown": markdown}
        if msgid:
            p["msgid"] = msgid
        if file_data:
            p["file_data"] = file_data if isinstance(file_data, list) else [file_data]
        return self.call("send_msg", p, timeout=120)

    def recall(self, appid: int, group: str, msgid: str, type_=0,
               seq=0, is_self=False) -> dict:
        """撤回消息。

        :param type_: 这里**是 0 基**：0=群 1=频道 2=私聊 3=频道私聊（服务端不 -1）
        :param seq: 日志里的 seq，给 0 就只调接口、不改本地日志
        :param is_self: True = 撤回机器人自己发的（plugin_ch 那条）
        """
        return self.call("deleteMsg", {
            "appid": appid, "groupId": group, "msgid": msgid,
            "type": type_, "seq": seq, "isSelf": bool(is_self),
        })

    def get_file(self, path: str) -> dict:
        """读 tmp/ 下的文件（返回 base64）。路径必须在 tmp/ 里，否则服务端拒绝。"""
        return self.data_of(self.call("getFile", {"path": path}), {}) or {}

    # ---------- 配置 / 规则 ----------
    def sys_config(self) -> list:
        """全局配置项（data/config.json 的白名单子集）：[{"key","label","type","value",...}]。"""
        return self.data_of(self.call("getSysConfig"), {}).get("items", []) or []

    def set_sys_config(self, values: dict) -> dict:
        """按 key 写回全局配置（只认白名单键，提交别的一律忽略）。

        ⚠ 端口 / SSL 这类改动写盘后要**重启框架**才生效。
        """
        return self.call("setSysConfig", {"values": values})

    def forbidden_words(self) -> str:
        """违禁词原文（一行一个）。"""
        return self.data_of(self.call("getForbiddenWords"), {}).get("text", "") or ""

    def set_forbidden_words(self, words) -> dict:
        """写违禁词并重建 AC 自动机。words 可以是多行字符串，也可以是 list。"""
        text = words if isinstance(words, str) else "\n".join(str(w) for w in words)
        return self.call("setForbiddenWords", {"text": text})

    def rule_file(self, file: str, appid: int = None) -> dict:
        """读规则文件（data/*_rules.json）：{"file","path","text","exists"}。

        带 appid 时额外返回该账号的 "rules" 数组（这几个文件顶层是 {"<appid>": [...]}）。
        """
        p = {"file": file}
        if appid:
            p["appid"] = appid
        return self.data_of(self.call("getRuleFile", p), {}) or {}

    def set_rule_file(self, file: str, text: str = None,
                      rules: list = None, appid: int = None) -> dict:
        """写规则文件。

        推荐走「按账号写」：appid + rules，只替换这个账号那一份，别的账号原样保留；
        给 text 则是整份覆盖。
        """
        p = {"file": file}
        if appid and rules is not None:
            p["appid"] = appid
            p["rules"] = list(rules)
        elif text is not None:
            p["text"] = text
        else:
            raise QiancaoError("要么给 appid + rules，要么给 text")
        return self.call("setRuleFile", p)

    def account_config(self, kind="basic", appid: int = 0) -> dict:
        """账号级配置：kind="basic"（基础）或 "ai"。返回 {"appid","fields"}。"""
        action = "getAiConfig" if kind == "ai" else "getBasicConfig"
        return self.data_of(self.call(action, {"appid": appid}), {}) or {}

    def set_account_config(self, values: dict, kind="basic", appid: int = 0) -> dict:
        """写账号级配置（values = {字段名: 值}，只认白名单字段）。"""
        action = "setAiConfig" if kind == "ai" else "setBasicConfig"
        return self.call(action, {"appid": appid, "values": values})

    def basic_config(self, appid: int = 0) -> dict:
        return self.account_config("basic", appid)

    def set_basic_config(self, values: dict, appid: int = 0) -> dict:
        return self.set_account_config(values, "basic", appid)

    def ai_config(self, appid: int = 0) -> dict:
        return self.account_config("ai", appid)

    def set_ai_config(self, values: dict, appid: int = 0) -> dict:
        return self.set_account_config(values, "ai", appid)

    def blacklist(self, appid: int = 0) -> list:
        """黑名单（按账号隔离）：[{"id","remark"}]。appid=0 用当前选中的账号。"""
        return self.data_of(self.call("getBlacklist", {"appid": appid}), {}).get("items", []) or []

    def set_blacklist(self, items, appid: int = 0) -> dict:
        """整份覆盖写黑名单。items = [{"id": "...", "remark": "..."}]。"""
        return self.call("setBlacklist", {"appid": appid, "items": list(items)})

    def model_config(self) -> dict:
        """Ai 模型配置（含 interfaces / models）。密钥在服务端是加密存的。"""
        return self.data_of(self.call("getModelConfig"), {}) or {}

    def set_model_config(self, interfaces=None, models=None) -> dict:
        """写 Ai 模型配置，只传要改的那部分（至少传一个）。"""
        p = {}
        if interfaces is not None:
            p["interfaces"] = interfaces
        if models is not None:
            p["models"] = models
        if not p:
            raise QiancaoError("interfaces / models 至少给一个")
        return self.call("setModelConfig", p)

    def fujia(self, appid: int = 0) -> dict:
        """附加模型：{"items":[...],"models":[...],"appid":...,"enabled":[...]}。"""
        return self.data_of(self.call("getFujia", {"appid": appid}), {}) or {}

    def set_fujia(self, items, appid: int = 0) -> dict:
        """写附加模型公共库（items = [{"name","role","mode"}]），并保存该账号的勾选。"""
        return self.call("setFujia", {"appid": appid, "items": list(items)})

    # ---------- HTTP（图床 / webhook）----------
    @property
    def http_base(self) -> str:
        if not self.http_port:
            raise QiancaoError("没找到 HTTP 端口（data/config.json 的 %s）" % CFG_HTTP_KEY)
        scheme = "https" if self.ssl_on else "http"
        return "%s://%s:%d" % (scheme, self.host, self.http_port)

    def _http(self, method: str, path: str, body: bytes = None,
              headers: dict = None, timeout: float = None) -> bytes:
        url = self.http_base + path
        req = urllib.request.Request(url, data=body, method=method, headers=headers or {})
        ctx = None
        if self.ssl_on:
            ctx = ssl.create_default_context()
            ctx.check_hostname = False
            ctx.verify_mode = ssl.CERT_NONE
        with urllib.request.urlopen(req, timeout=timeout or self.timeout, context=ctx) as r:
            return r.read()

    def http_url(self, local_path: str) -> str:
        """把本地文件路径变成图床直链（不做上传，只是拼 URL；文件必须已在服务器可见位置）。"""
        abs_path = os.path.abspath(local_path)
        return self.http_base + "/?path=" + urllib.parse.quote(abs_path, safe="")

    def http_read(self, local_path: str) -> bytes:
        """通过 HTTP 读图床里的文件（GET /?path=...）。

        ⚠ 服务端只放行**图片后缀**（jpg/png/gif/webp/bmp/svg 等），其它类型一律 404 ——
        这是 handleGet 的既有策略，不是本客户端限制。
        """
        return self._http("GET", "/?path=" + urllib.parse.quote(os.path.abspath(local_path), safe=""))

    def http_upload(self, file_path: str, field: str = "file") -> dict:
        """multipart 上传到 /upload（按内容 MD5 命名去重），回 {"url","hash"}。"""
        with open(file_path, "rb") as f:
            data = f.read()
        boundary = "----qiancao" + uuid.uuid4().hex
        fname = os.path.basename(file_path).replace('"', "_")
        body = b"".join([
            ("--%s\r\n" % boundary).encode(),
            ('Content-Disposition: form-data; name="%s"; filename="%s"\r\n' % (field, fname)).encode("utf-8"),
            b"Content-Type: application/octet-stream\r\n\r\n",
            data, b"\r\n",
            ("--%s--\r\n" % boundary).encode(),
        ])
        raw = self._http("POST", "/upload", body,
                         {"Content-Type": "multipart/form-data; boundary=%s" % boundary},
                         timeout=max(self.timeout, 60))
        return json.loads(raw.decode("utf-8", "replace") or "{}")

    def http_upload_by_path(self, file_path: str) -> dict:
        """让服务器自己读本地文件并入库（/upload_by_path，**只允许本机调用**）。"""
        body = json.dumps({"path": os.path.abspath(file_path)}).encode("utf-8")
        raw = self._http("POST", "/upload_by_path", body, {"Content-Type": "application/json"})
        return json.loads(raw.decode("utf-8", "replace") or "{}")

    def webhook(self, appid: int, payload: dict, secret: str = "", timeout: float = 30.0) -> str:
        """手工打 QQ 官方 webhook（一般只有自建网关/联调时才用）。"""
        path = "/webhook/%d/%s" % (appid, secret) if secret else "/webhook/%d" % appid
        raw = self._http("POST", path, json.dumps(payload, ensure_ascii=False).encode("utf-8"),
                         {"Content-Type": "application/json"}, timeout=timeout)
        return raw.decode("utf-8", "replace")


def connect(**kwargs) -> Qiancao:
    """快捷函数：等价于 Qiancao(**kwargs)。"""
    return Qiancao(**kwargs)


# ---------------------------------------------------------------- 命令行
def _print(obj):
    if isinstance(obj, (dict, list)):
        text = json.dumps(obj, ensure_ascii=False, indent=2)
    else:
        text = str(obj)
    try:
        print(text)
    except UnicodeEncodeError:
        print(text.encode("utf-8", "replace").decode("utf-8", "replace"))


def _cmd_plugins(qc, args):
    items = qc.plugin_list()
    if args.json:
        return items
    lines = ["%-3s %-24s %-8s %-4s %-8s %s" % ("#", "名称", "类型", "启用", "版本", "路径")]
    for i, p in enumerate(items):
        lines.append("%-3d %-24s %-8s %-4s %-8s %s" % (
            i, str(p.get("name", ""))[:24],
            str(p.get("typeName") or p.get("type", "")),
            "是" if p.get("enabled") else "否",
            str(p.get("version", ""))[:8], p.get("path", "")))
    return "\n".join(lines)


def _cmd_market(qc, args):
    items = qc.market_list()
    if args.json:
        return items
    lines = ["%-30s %-10s %-8s %s" % ("名称", "版本", "类型", "简介")]
    for p in items:
        lines.append("%-30s %-10s %-8s %s" % (
            str(p.get("name", ""))[:30], str(p.get("versionName", ""))[:10],
            str(p.get("type", ""))[:8], str(p.get("remark", ""))[:40]))
    return "\n".join(lines)


def _cmd_install(qc, args):
    def cb(msg):
        stage = msg.get("stage", "")
        pct = msg.get("percent")
        log = msg.get("log")
        if log:
            print("  " + str(log).rstrip(), file=sys.stderr)
        elif pct is not None:
            print("  [%s] %s%%" % (stage, pct), file=sys.stderr)
        elif stage:
            print("  [%s] %s" % (stage, msg.get("msg", "")), file=sys.stderr)

    res = qc.market_install(args.name, on_progress=None if args.quiet else cb)
    return res.get("msg") or {"installed": args.name, "success": res.get("success")}


def build_parser():
    p = argparse.ArgumentParser(
        prog="qiancao_api.py",
        description="纯白铃外部控制客户端（WebSocket + HTTP）",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="例：python qiancao_api.py plugins  /  python qiancao_api.py enable 纯白世界",
    )
    p.add_argument("--host", default=DEFAULT_HOST, help="服务地址（默认 127.0.0.1）")
    p.add_argument("--port", type=int, default=None, help="WebSocket 端口（默认读 data/config.json）")
    p.add_argument("--http-port", type=int, default=None, help="HTTP 端口（默认读 config）")
    p.add_argument("--token", default="", help="WS token（本机可留空）")
    p.add_argument("--ssl", action="store_true", help="走 wss/https")
    p.add_argument("--timeout", type=float, default=30.0, help="请求超时秒数")

    # --json 在子命令前后都要认（`plugins --json` 和 `--json plugins`），
    # 所以子命令用 parents 继承一份，默认值用 SUPPRESS 免得把前面写的覆盖掉。
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--json", action="store_true", default=argparse.SUPPRESS,
                        help="原样输出 JSON")
    p.add_argument("--json", action="store_true", help="原样输出 JSON")

    sub = p.add_subparsers(dest="cmd", required=True)

    sub.add_parser("info", parents=[common], help="系统概览")
    sub.add_parser("plugins", parents=[common], help="插件列表")
    sub.add_parser("scan", parents=[common], help="扫描可加载插件")
    sub.add_parser("bots", parents=[common], help="机器人列表")
    sp = sub.add_parser("accounts", parents=[common], help="账号列表")
    sp.add_argument("--secret", action="store_true", help="包含 secret（默认不带）")
    sub.add_parser("groups", parents=[common], help="群/会话列表")
    sub.add_parser("market", parents=[common], help="插件市场列表")
    sub.add_parser("config", parents=[common], help="当前读到的端口 / 配置文件位置")

    for name, helptext in (("enable", "启用插件"), ("disable", "禁用插件"),
                           ("reload", "重载插件"), ("uninstall", "卸载插件")):
        sp = sub.add_parser(name, parents=[common], help=helptext)
        sp.add_argument("name", help="插件名 / id / uuid / 路径 / 序号")

    sp = sub.add_parser("account", parents=[common], help="对某个账号启用/禁用插件")
    sp.add_argument("name", help="插件名")
    sp.add_argument("appid", type=int, help="账号 appid")
    sp.add_argument("--off", action="store_true", help="禁用（默认启用）")

    sp = sub.add_parser("load", parents=[common], help="按路径加载插件")
    sp.add_argument("path", help="DLL/SO 文件或含 main.py 的目录")

    sp = sub.add_parser("install", parents=[common], help="从市场安装插件")
    sp.add_argument("name", help="市场里的插件名")
    sp.add_argument("--quiet", action="store_true", help="不打印安装进度")

    for name, helptext in (("login", "登录机器人"), ("logout", "下线机器人")):
        sp = sub.add_parser(name, parents=[common], help=helptext)
        sp.add_argument("appid", type=int)

    sp = sub.add_parser("send", parents=[common], help="发消息")
    sp.add_argument("--appid", type=int, required=True)
    sp.add_argument("--group", required=True, help="群 openid / 私聊对方 openid")
    sp.add_argument("--text", required=True)
    sp.add_argument("--type", type=int, default=1, help="1=群 2=频道 3=私聊 4=频道私聊")
    sp.add_argument("--msgid", default="", help="被动回复的 msgid（主动发留空）")
    sp.add_argument("--markdown", type=int, default=0)

    sp = sub.add_parser("logs", parents=[common], help="运行日志")
    sp.add_argument("--type", type=int, default=0)
    sp.add_argument("--count", type=int, default=50)

    sp = sub.add_parser("call", parents=[common], help="任意 action（兜底）")
    sp.add_argument("action", help="动作名，如 getSysInfo")
    sp.add_argument("params", nargs="?", default="{}", help="参数 JSON，默认 {}")

    return p


def main(argv=None) -> int:
    args = build_parser().parse_args(argv)

    if args.cmd == "config":
        cfg = load_config()
        _print({
            "config_path": cfg.get("__path__", "（没找到）"),
            "webws_p": cfg.get(CFG_WS_KEY),
            "webhook_p": cfg.get(CFG_HTTP_KEY),
            "SSL": cfg.get("SSL", False),
        })
        return 0

    try:
        qc = Qiancao(host=args.host, ws_port=args.port, http_port=args.http_port,
                     token=args.token, ssl_on=(True if args.ssl else None),
                     timeout=args.timeout)
    except QiancaoError as e:
        print("连接失败：%s" % e, file=sys.stderr)
        return 2

    try:
        if args.cmd == "info":
            out = qc.sys_info()
        elif args.cmd == "plugins":
            out = _cmd_plugins(qc, args)
        elif args.cmd == "scan":
            out = qc.plugin_scan()
        elif args.cmd == "bots":
            out = qc.bot_list()
        elif args.cmd == "accounts":
            out = qc.accounts(with_secret=args.secret)
        elif args.cmd == "groups":
            out = qc.groups()
        elif args.cmd == "market":
            out = _cmd_market(qc, args)
        elif args.cmd == "enable":
            out = qc.plugin_enable(args.name, True)
        elif args.cmd == "disable":
            out = qc.plugin_enable(args.name, False)
        elif args.cmd == "reload":
            out = qc.plugin_reload(args.name)
        elif args.cmd == "uninstall":
            out = qc.plugin_uninstall(args.name)
        elif args.cmd == "account":
            out = qc.plugin_account(args.name, args.appid, not args.off)
        elif args.cmd == "load":
            out = qc.plugin_load(args.path)
        elif args.cmd == "install":
            out = _cmd_install(qc, args)
        elif args.cmd == "login":
            out = qc.login_bot(args.appid)
        elif args.cmd == "logout":
            out = qc.logout_bot(args.appid)
        elif args.cmd == "send":
            out = qc.send_msg(args.appid, args.group, args.text,
                              type_=args.type, msgid=args.msgid, markdown=args.markdown)
        elif args.cmd == "logs":
            out = qc.logs(args.type, args.count)
        elif args.cmd == "call":
            try:
                params = json.loads(args.params)
            except Exception as e:
                print("params 不是合法 JSON：%s" % e, file=sys.stderr)
                return 2
            out = qc.request(args.action, params if isinstance(params, dict) else {})
        else:
            print("未知命令：%s" % args.cmd, file=sys.stderr)
            return 2
    except QiancaoError as e:
        print("失败：%s" % e, file=sys.stderr)
        return 1
    except (ConnectionError, OSError) as e:
        print("连接断了：%s" % e, file=sys.stderr)
        return 3
    finally:
        qc.close()

    _print(out)
    return 0


if __name__ == "__main__":
    try:                                    # 老控制台按 GBK 输出中文不至于炸
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    sys.exit(main())
