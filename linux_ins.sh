#!/usr/bin/env bash
# 纯白铃 Linux 安装脚本
#
#   bash install.sh                  安装 → 注册系统服务 → 开机自启（模式自动判断）
#   bash install.sh --mode gui       有本地桌面，直接显示窗口
#   bash install.sh --mode vnc       无屏服务器 + 远程桌面（Xvfb + openbox + x11vnc）
#   bash install.sh --mode headless  只跑后台，不显示界面（浏览器 WebUI 管理）
#   bash install.sh --no-start       只安装，不启动
#   bash install.sh --no-wait        装完直接返回，不等程序就绪
#   SPECIFIC_VERSION=1.5.6.184 bash install.sh
#
# 装完是一个 systemd 服务 `qiancao`：开机自启、崩溃 5 秒自动重启、断 ssh 不受影响。
# 之后用 qiancao 命令管理：qiancao status | restart | mode vnc | log | url
set -euo pipefail

REPO="linglan2/chun-bai-ling-dang"
APP_DIR="${QIANCAO_DIR:-$HOME/qiancao}"
VERSION="${SPECIFIC_VERSION:-}"
MODE=""
AUTO_START=1
WAIT_READY=1

usage() {
    sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
    case "$1" in
        --mode) MODE="${2:-}"; shift 2 ;;
        --mode=*) MODE="${1#*=}"; shift ;;
        --no-start) AUTO_START=0; shift ;;
        --no-wait) WAIT_READY=0; shift ;;
        -h | --help) usage; exit 0 ;;
        *) echo "未知参数: $1（-h 看帮助）" >&2; exit 2 ;;
    esac
done
case "$MODE" in
    "" | auto | gui | vnc | headless) ;;
    *) echo "--mode 只能是 auto / gui / vnc / headless" >&2; exit 2 ;;
esac

info() { printf '\033[32m[INFO]\033[0m %s\n' "$*"; }
warn() { printf '\033[33m[WARN]\033[0m %s\n' "$*"; }
die() { printf '\033[31m[ERROR]\033[0m %s\n' "$*" >&2; exit 1; }

# ---------- 没指定 --mode 就问一句（非交互环境按 auto 判断） ----------
if [ -z "$MODE" ]; then
    if [ -t 0 ] && [ -t 1 ]; then
        DEF=3
        if [ -n "${DISPLAY:-}" ] || [ -n "${WAYLAND_DISPLAY:-}" ]; then DEF=1; fi
        echo
        echo "请选择运行方式："
        echo "  1) 有本地桌面，直接显示窗口（gui）"
        echo "  2) 无桌面的服务器，用远程桌面连进来看（vnc，配 TigerVNC）"
        echo "  3) 只跑后台，用浏览器 WebUI 管理（headless，最省资源）"
        printf '输入 1/2/3（直接回车 = %s）: ' "$DEF"
        read -r SEL || SEL=""
        if [ -z "$SEL" ]; then SEL="$DEF"; fi
        case "$SEL" in
            1) MODE=gui ;;
            2) MODE=vnc ;;
            3) MODE=headless ;;
            *) die "无效选择: $SEL（只能是 1/2/3）" ;;
        esac
        echo
    else
        MODE=auto
    fi
fi

SUDO=""
[ "$(id -u)" -ne 0 ] && SUDO="sudo"

# ---------- 依赖：只需要 7z 和 curl（不再依赖 jq） ----------
SEVENZIP=$(command -v 7zz || command -v 7z || true)
if [ -z "$SEVENZIP" ]; then
    warn "未找到 7zz/7z，正在安装..."
    if command -v apt-get > /dev/null; then
        $SUDO apt-get update -qq
        $SUDO apt-get install -y 7zip || $SUDO apt-get install -y p7zip-full || true
    elif command -v dnf > /dev/null; then
        $SUDO dnf install -y 7zip || $SUDO dnf install -y p7zip || true
    elif command -v yum > /dev/null; then
        $SUDO yum install -y 7zip || $SUDO yum install -y p7zip || true
    fi
    SEVENZIP=$(command -v 7zz || command -v 7z || true)
    [ -n "$SEVENZIP" ] || die "7z 装不上，请手动安装 7zip 或 p7zip-full 后重试"
fi
command -v curl > /dev/null || die "需要 curl，请先安装（apt install curl）"

# ---------- 解析下载地址 ----------
if [ -n "$VERSION" ]; then
    URL="https://gitee.com/$REPO/releases/download/$VERSION/%E7%BA%AF%E7%99%BD%E9%93%83-linux-${VERSION#v}-Release.7z"
    info "指定版本: $VERSION"
else
    info "获取最新 Release..."
    JSON=$(curl -fsSL --connect-timeout 15 --retry 3 "https://gitee.com/api/v5/repos/$REPO/releases/latest") \
        || die "Release API 请求失败，检查网络（或指定版本：SPECIFIC_VERSION=1.5.6.184 bash install.sh）"
    URL=$(printf '%s' "$JSON" | grep -oE 'https://[^"]*linux[^"]*\.7z' | sed -n 1p | sed 's|\\/|/|g' || true)
    [ -n "$URL" ] || die "Release 里没有 Linux 安装包，可用 SPECIFIC_VERSION 指定版本"
fi

# ---------- 下载（断点续传；用 7z 自检，避免复用半截文件） ----------
TMP="/tmp/$(basename "$URL" | sed 's/?.*//')"
if "$SEVENZIP" t "$TMP" > /dev/null 2>&1; then
    info "安装包已存在且校验通过，跳过下载"
else
    info "下载安装包..."
    curl -fL -C - --connect-timeout 15 --retry 3 -o "$TMP" "$URL" 2> /dev/null \
        || curl -fL --connect-timeout 15 --retry 3 -o "$TMP" "$URL" \
        || die "下载失败"
    "$SEVENZIP" t "$TMP" > /dev/null 2>&1 || die "下载的安装包损坏，重跑一次试试"
fi

# ---------- 停掉正在跑的旧实例（否则覆盖 qiancao 会报 Text file busy） ----------
if [ -d /run/systemd/system ] && $SUDO systemctl is-active --quiet qiancao 2> /dev/null; then
    info "停止正在运行的服务..."
    $SUDO systemctl stop qiancao || true
fi
if command -v pkill > /dev/null 2>&1; then
    pkill -x qiancao 2> /dev/null || true
    sleep 1
fi
[ -f "$APP_DIR/data/config.json" ] && warn "检测到已有配置和数据库，安装只覆盖程序文件，data/ 不受影响"

# ---------- 解压 + 整理 ----------
info "解压到 $APP_DIR ..."
mkdir -p "$APP_DIR"
cd "$APP_DIR"
"$SEVENZIP" x -aoa "$TMP" > /dev/null || die "解压失败"

# 顶层可能多套一层「纯白铃-linux-x.x.x/」，摊平到根
TOP=$(ls -d 纯白铃-linux-* 2> /dev/null | sed -n 1p || true)
if [ -n "$TOP" ] && [ -d "$TOP" ]; then
    shopt -s dotglob nullglob
    mv "$TOP"/* ./ 2> /dev/null || true
    shopt -u dotglob nullglob
    rmdir "$TOP" 2> /dev/null || true
fi

# 可执行文件挪到根目录（AppRun 里用的是 $HERE/qiancao）
if [ -f usr/bin/qiancao ]; then
    mv usr/bin/qiancao ./
fi
if [ -f AppRun ]; then
    sed -i 's|exec "\$HERE/usr/bin/qiancao"|exec "\$HERE/qiancao"|' AppRun
    chmod +x AppRun
fi
if [ -f qiancao ]; then
    chmod +x qiancao
fi

# 补全包在就保留 .env_ready，否则 AppRun 下次会白下 65MB
[ -f usr/lib/libQt5Core.so.5 ] || rm -f .env_ready
info "安装完成：$APP_DIR"

# 模式：auto 在这里就定死（systemd 里没有 DISPLAY，交给运行时判断会永远落到 headless）
if [ "$MODE" = auto ]; then
    if [ -n "${DISPLAY:-}" ] || { [ -n "${WAYLAND_DISPLAY:-}" ] && [ -n "${XDG_RUNTIME_DIR:-}" ]; }; then
        MODE=gui
    else
        MODE=headless
    fi
    info "自动判断模式: $MODE"
fi

# ---------- 生成启动器 / 管理命令 / 服务单元 ----------
write_launcher() {
    mkdir -p "$APP_DIR/svc"
    printf '%s\n' "$MODE" > "$APP_DIR/svc/mode"

    cat > "$APP_DIR/svc/qiancao-run.sh" <<'EOS'
#!/bin/bash
# 纯白铃 Linux 统一启动器（install.sh 生成，别手改：重装会覆盖）
#   qiancao-run.sh           按 svc/mode 里记录的模式启动（systemd 走这个）
#   qiancao-run.sh gui       有本地桌面，直接显示窗口
#   qiancao-run.sh vnc       无屏：Xvfb + openbox + x11vnc，远程桌面连进来
#   qiancao-run.sh headless  只跑后台（offscreen），用浏览器 WebUI 管理
#
# 可用环境变量（写进 /etc/systemd/system/qiancao.service 的 Environment=）：
#   QIANCAO_DISPLAY   虚拟屏编号，默认 :99
#   QIANCAO_GEOM      分辨率，默认 1600x900x24
#   QIANCAO_VNC_PORT  VNC 端口，默认 5900
HERE=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)
cd "$HERE" || exit 1

MODE="${1:-}"
if [ -z "$MODE" ]; then
    MODE=$(cat "$HERE/svc/mode" 2>/dev/null || true)
fi
case "$MODE" in
    gui | vnc | headless) ;;
    *)
        echo "未知模式: '$MODE'（gui / vnc / headless）" >&2
        exit 2
        ;;
esac

# ── 有桌面：直接显示 ──
if [ "$MODE" = gui ]; then
    exec ./AppRun
fi

# ── 无界面：只跑后台 ──
if [ "$MODE" = headless ]; then
    exec ./AppRun --headless
fi

# ── vnc：虚拟屏 + 窗口管理器 + 主程序 + x11vnc ──
export DISPLAY="${QIANCAO_DISPLAY:-:99}"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/tmp/runtime-root}"
GEOM="${QIANCAO_GEOM:-1600x900x24}"
VPORT="${QIANCAO_VNC_PORT:-5900}"

for b in Xvfb openbox x11vnc; do
    if ! command -v "$b" > /dev/null 2>&1; then
        echo "[vnc] 缺 $b，尝试安装..."
        apt-get update -qq || true
        DEBIAN_FRONTEND=noninteractive apt-get install -y xvfb openbox x11vnc || {
            echo "[vnc] 装不上 $b：请手动 apt install xvfb openbox x11vnc" >&2
            exit 1
        }
        break
    fi
done

# 上一轮没死干净会占着端口/屏幕，先清
pkill -x qiancao 2> /dev/null
pkill -f 'x11vnc' 2> /dev/null
pkill -f "Xvfb $DISPLAY" 2> /dev/null
sleep 1
# Xvfb 被 kill -9 会留下锁文件，不清掉下次起不来（"Server is already active for display"）
rm -f "/tmp/.X${DISPLAY#:}-lock" "/tmp/.X11-unix/X${DISPLAY#:}" 2> /dev/null

mkdir -p "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR" 2> /dev/null

Xvfb "$DISPLAY" -screen 0 "$GEOM" > /tmp/xvfb.log 2>&1 &
sleep 1
openbox > /tmp/openbox.log 2>&1 &
sleep 1

# 输出两路都要留：journald（journalctl -u qiancao 看）+ /tmp/qiancao.log（老习惯）
./AppRun > >(tee -a /tmp/qiancao.log) 2>&1 &
APP_PID=$!

VNC_ARGS=(-display "$DISPLAY" -localhost -rfbport "$VPORT" -forever -shared -quiet)
if [ -f "$HERE/svc/vnc.pass" ]; then
    VNC_ARGS+=(-rfbauth "$HERE/svc/vnc.pass")
else
    VNC_ARGS+=(-nopw)
fi
x11vnc "${VNC_ARGS[@]}" > /tmp/x11vnc.log 2>&1 &
VNC_PID=$!

trap 'kill "$VNC_PID" 2>/dev/null; pkill -f "Xvfb $DISPLAY" 2>/dev/null; exit 0' TERM INT

# 主程序退出 → 整个会话退出 → systemd 5 秒后重拉
while kill -0 "$APP_PID" 2> /dev/null; do
    sleep 2
done
kill "$VNC_PID" 2> /dev/null
pkill -f "Xvfb $DISPLAY" 2> /dev/null
exit 1
EOS

    cat > "$APP_DIR/AppRun-nogui" <<'EOS'
#!/bin/bash
# 不带界面的启动入口（等价于 qiancao-run.sh headless）
exec "$(dirname "$(readlink -f "$0")")/svc/qiancao-run.sh" headless
EOS

    cat > "$APP_DIR/svc/qiancao" <<'EOS'
#!/bin/bash
# 纯白铃服务管理（install.sh 生成）
#   qiancao status | start | stop | restart | log | url | wait [秒]
#   qiancao mode gui|vnc|headless     切换启动模式并重启
#   qiancao uninstall                 卸载服务（不删程序目录）
APP_DIR="__APP_DIR__"
UNIT=qiancao.service
MODE_FILE="$APP_DIR/svc/mode"

SUDO=""
[ "$(id -u)" -ne 0 ] && SUDO="sudo"

urls() {
    {
        $SUDO journalctl -u "$UNIT" --no-pager -o cat 2> /dev/null || true
        [ -f /tmp/qiancao.log ] && tail -n 300 /tmp/qiancao.log
    } | grep -oE 'https?://[^ ]*token=[A-Za-z0-9_-]+' | awk '!seen[$0]++' || true
}

case "${1:-status}" in
    status)
        $SUDO systemctl status "$UNIT" --no-pager -l
        printf '\n模式: %s\n' "$(cat "$MODE_FILE" 2> /dev/null || echo 未知)"
        ;;
    start | stop | restart)
        $SUDO systemctl "$1" "$UNIT"
        ;;
    log)
        if [ "${2:-}" = "-f" ]; then
            $SUDO journalctl -u "$UNIT" -f -o cat
            exit 0
        fi
        $SUDO journalctl -u "$UNIT" -n 80 --no-pager -o cat
        if [ -f /tmp/qiancao.log ]; then
            printf '\n--- /tmp/qiancao.log ---\n'
            tail -n 40 /tmp/qiancao.log
        fi
        ;;
    url)
        OUT=$(urls)
        if [ -z "$OUT" ]; then
            echo "还没拿到地址：可能仍在下载补全包，用 qiancao log 看进度" >&2
            exit 1
        fi
        printf '%s\n' "$OUT"
        ;;
    wait)
        # 就绪判据：抓到 WebUI 地址（只有 headless 会打印）或 主程序连续 8 秒存活
        LIMIT="${2:-300}"
        T=0
        ALIVE=0
        while [ "$T" -lt "$LIMIT" ]; do
            OUT=$(urls)
            if [ -n "$OUT" ]; then
                printf '%s\n' "$OUT"
                exit 0
            fi
            if pgrep -x qiancao > /dev/null 2>&1; then
                ALIVE=$((ALIVE + 1))
                if [ "$ALIVE" -ge 2 ]; then
                    MODE=$(cat "$MODE_FILE" 2> /dev/null || echo "?")
                    case "$MODE" in
                        headless) echo "进程起来了，但还没等到 WebUI token（可能卡在下载补全包）" >&2 ;;
                        *) echo "已启动（模式 $MODE）：界面在 VNC 里，WebUI 链接点【设置 → 复制聊天室链接】" >&2 ;;
                    esac
                    exit 0
                fi
            else
                ALIVE=0
            fi
            sleep 4
            T=$((T + 4))
            printf '.' >&2
        done
        exit 1
        ;;
    mode)
        case "${2:-}" in
            gui | vnc | headless) ;;
            *)
                echo "用法: qiancao mode gui|vnc|headless" >&2
                exit 2
                ;;
        esac
        printf '%s\n' "$2" > "$MODE_FILE"
        echo "模式已切换为 $2，重启服务..."
        $SUDO systemctl restart "$UNIT"
        ;;
    uninstall)
        $SUDO systemctl disable --now "$UNIT" 2> /dev/null || true
        $SUDO rm -f "/etc/systemd/system/$UNIT"
        $SUDO systemctl daemon-reload
        $SUDO rm -f /usr/local/bin/qiancao
        echo "服务已卸载，程序目录保留：$APP_DIR"
        ;;
    *)
        sed -n '3,5p' "$0" | sed 's/^# \{0,1\}//'
        exit 2
        ;;
esac
EOS

    cat > "$APP_DIR/svc/qiancao.service" <<'EOS'
[Unit]
Description=qiancao (纯白铃)
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
WorkingDirectory=__APP_DIR__
ExecStart=__APP_DIR__/svc/qiancao-run.sh
Restart=always
RestartSec=5
KillMode=control-group
TimeoutStopSec=20

[Install]
WantedBy=multi-user.target
EOS

    sed -i "s|__APP_DIR__|$APP_DIR|g" "$APP_DIR/svc/qiancao" "$APP_DIR/svc/qiancao.service"
    chmod +x "$APP_DIR/svc/qiancao-run.sh" "$APP_DIR/svc/qiancao" "$APP_DIR/AppRun-nogui"
}

write_launcher

info "注册系统服务..."
if [ -d /run/systemd/system ]; then
    $SUDO cp -f "$APP_DIR/svc/qiancao.service" /etc/systemd/system/qiancao.service
    $SUDO cp -f "$APP_DIR/svc/qiancao" /usr/local/bin/qiancao
    $SUDO chmod +x /usr/local/bin/qiancao
    $SUDO systemctl daemon-reload
    if [ "$AUTO_START" -eq 1 ]; then
        $SUDO systemctl enable --now qiancao.service
    else
        $SUDO systemctl enable qiancao.service
    fi
    info "服务已注册：qiancao.service"
else
    warn "这台机器没有 systemd（容器/精简系统），退化成后台进程"
    if [ "$AUTO_START" -eq 1 ]; then
        setsid nohup "$APP_DIR/svc/qiancao-run.sh" > /tmp/qiancao.log 2>&1 < /dev/null &
        info "已在后台启动（重启机器不会自动拉起），日志：/tmp/qiancao.log"
    fi
fi

if [ "$AUTO_START" -eq 0 ]; then
    info "已指定 --no-start。以后启动：systemctl start qiancao  或  $APP_DIR/AppRun-nogui"
    exit 0
fi

case "$MODE" in
    headless)
        info "无界面模式。首次启动会在后台下载 Qt/Python 补全包（约 65MB），可能几分钟"
        ;;
    vnc)
        info "远程桌面模式：VNC 只监听 127.0.0.1:5900，必须走 SSH 隧道"
        info "  ssh -N -L 5900:127.0.0.1:5900 $(id -un)@<本机IP>   然后用 TigerVNC 连 127.0.0.1:5900"
        ;;
    gui)
        info "图形模式：窗口会显示在本地桌面"
        ;;
esac

if [ "$WAIT_READY" -eq 1 ]; then
    CTL="$APP_DIR/svc/qiancao"
    if [ ! -x "$CTL" ]; then
        CTL=""
    fi
    if [ -n "$CTL" ]; then
        info "等待程序启动（首次要下补全包；想看实时输出就 Ctrl+C 后 qiancao log -f）"
        if QURL=$("$CTL" wait 300); then
            if [ -n "$QURL" ]; then
                printf '\n\033[32m就绪\033[0m  WebUI 地址：\n%s\n\n' "$QURL"
            fi
        else
            warn "300 秒还没起来，下面是最近的输出："
            "$CTL" log || true
            warn "看实时输出：qiancao log -f"
        fi
    fi
fi

printf '管理命令：\n  qiancao status    查看状态\n  qiancao log       看日志\n  qiancao url       打印 WebUI 地址\n  qiancao restart   重启\n  qiancao mode vnc  切换模式（gui / vnc / headless）\n'
