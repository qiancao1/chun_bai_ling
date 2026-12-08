#!/usr/bin/env bash
# 纯白铃 Linux 安装脚本
#
#   bash install.sh                  安装 → 注册服务 → 启动（有终端会问用哪种模式）
#   bash install.sh --mode gui       有本地桌面，直接显示窗口
#   bash install.sh --mode vnc       无屏服务器 + 远程桌面（Xvfb + openbox + x11vnc）
#   bash install.sh --mode headless  只跑后台，不显示界面（浏览器 WebUI 管理）
#   bash install.sh --no-start       只安装，不启动
#   bash install.sh --no-wait        装完直接返回，不等程序就绪
#   SPECIFIC_VERSION=1.6.5.231 bash install.sh
#
# 有 systemd 就装成服务 qiancao：开机自启、崩了 5 秒自动重拉、断 ssh 不受影响。
# 没有 systemd（WSL / 容器 / 精简系统）自动退化成后台守护进程：同样 5 秒重拉，
# 只是不随开机启动。两种情况装完都能用 qiancao 命令管理。
set -euo pipefail

REPO="linglan2/chun-bai-ling-dang"
APP_DIR="${QIANCAO_DIR:-$HOME/qiancao}"
VERSION="${SPECIFIC_VERSION:-}"
MODE=""
AUTO_START=1
WAIT_READY=1

usage() {
    cat <<'EOT'
用法: bash install.sh [--mode gui|vnc|headless] [--no-start] [--no-wait]

  --mode gui        有本地桌面，直接显示窗口
  --mode vnc        无屏服务器 + 远程桌面（Xvfb + openbox + x11vnc）
  --mode headless   只跑后台，用浏览器 WebUI 管理
  --no-start        只安装，不启动
  --no-wait         装完直接返回，不等程序就绪
  SPECIFIC_VERSION=1.6.5.231 bash install.sh   指定版本

不写 --mode 且是交互终端时，会列 1/2/3 让你自己选。
EOT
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

HAS_SYSTEMD=0
if [ -d /run/systemd/system ] && command -v systemctl > /dev/null 2>&1; then
    HAS_SYSTEMD=1
fi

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
        || die "Release API 请求失败，检查网络（或指定版本：SPECIFIC_VERSION=1.6.5.231 bash install.sh）"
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
if [ "$HAS_SYSTEMD" -eq 1 ] && $SUDO systemctl is-active --quiet qiancao 2> /dev/null; then
    info "停止正在运行的服务..."
    $SUDO systemctl stop qiancao || true
elif [ -x "$APP_DIR/svc/qiancao" ]; then
    info "停止正在运行的后台实例..."
    "$APP_DIR/svc/qiancao" stop > /dev/null 2>&1 || true
fi
# ⚠ 别用 `pkill -x qiancao`：管理命令 `svc/qiancao` 的进程名也叫 qiancao，
# 会连"正在执行 stop 的那个子进程"一起杀掉（用户日志里那句莫名其妙的
# "Terminated" 就是这么来的）。只按主程序可执行文件的绝对路径匹配。
if command -v pkill > /dev/null 2>&1; then
    pkill -f "^$APP_DIR/qiancao( |\$)" 2> /dev/null || true
    sleep 1
fi
[ -f "$APP_DIR/data/config.json" ] && warn "检测到已有配置和数据库，安装只覆盖程序文件，data/ 不受影响"

# ⚠ 源码目录踩坑（踩过）：APP_DIR 默认 $HOME/qiancao，很多人也把源码 rsync 到同一个
# 目录编译（$HOME/qiancao/build）。源码树的同步/清理会把 svc/、AppRun、qiancao 删掉，
# 之后 start 只报 `setsid: failed to execute .../svc/qiancao-supervise.sh: No such file`。
# 这里只提示，不阻止（有人就愿意原地装）。
if [ -f "$APP_DIR/build/CMakeCache.txt" ] || [ -f "$APP_DIR/CMakeLists.txt" ]; then
    warn "注意：$APP_DIR 看起来同时是源码编译目录（有 CMakeLists.txt / build/CMakeCache.txt）"
    warn "  安装会重新生成 svc/ 并覆盖 AppRun、qiancao；build/ 与源码会保留但混在一起"
    warn "  以后编译完只替换二进制：cp -f $APP_DIR/build/qiancao $APP_DIR/qiancao && qiancao restart"
    warn "  想彻底分开：QIANCAO_DIR=$HOME/qiancao-app bash install.sh（装到另一个目录）"
fi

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

# 包里必须真有 qiancao 主程序。之前 1.6.5.229 的 release 资产放成了 Windows 包，
# 解压完没有 qiancao，后面的步骤全靠 `if [ -f ... ]` 静默跳过，装完啥也跑不起来。
if [ ! -f qiancao ]; then
    rm -f "$TMP"
    die "安装包里没有 qiancao 主程序（大概是 Windows 包套了 linux 的名字）。已删除 $TMP，请重跑一次重新下载"
fi
if ! head -c 4 qiancao | grep -q ELF; then
    rm -f "$TMP"
    die "下载到的 qiancao 不是 Linux 可执行文件（文件头不是 ELF），已删除 $TMP，请重跑一次"
fi
if [ ! -f AppRun ]; then
    rm -f "$TMP"
    die "安装包里没有 AppRun，包不完整。已删除 $TMP，请重跑一次"
fi
chmod +x qiancao AppRun
if [ -f AppRun ]; then
    sed -i 's|exec "\$HERE/usr/bin/qiancao"|exec "\$HERE/qiancao"|' AppRun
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

# gui 但根本没有 DISPLAY（典型：没开 WSLg 的 WSL、ssh 进来的机器）→ 直接换 headless，
# 否则 Qt 只会甩一句 "could not connect to display" 就退出，用户看到的就是"没反应"。
if [ "$MODE" = gui ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    warn "选了 gui 但当前环境没有 DISPLAY（没有图形界面 / 没开 WSLg），改用 headless 模式"
    warn "  以后要开窗口：在有桌面的终端里执行  DISPLAY=:0 qiancao mode gui"
    MODE=headless
fi

# ---------- 生成启动器 / 守护脚本 / 管理命令 / 服务单元 ----------
write_launcher() {
    mkdir -p "$APP_DIR/svc"
    printf '%s\n' "$MODE" > "$APP_DIR/svc/mode"

    cat > "$APP_DIR/svc/qiancao-run.sh" <<'EOS'
#!/bin/bash
# 纯白铃 Linux 统一启动器（install.sh 生成，别手改：重装会覆盖）
#   qiancao-run.sh           按 svc/mode 里记录的模式启动
#   qiancao-run.sh gui       有本地桌面，直接显示窗口
#   qiancao-run.sh vnc       无屏：Xvfb + openbox + x11vnc，远程桌面连进来
#   qiancao-run.sh headless  只跑后台（offscreen），用浏览器 WebUI 管理
#
# 可用环境变量（systemd 用户写进 qiancao.service 的 Environment=）：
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
    if [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
        echo "[gui] 没有 DISPLAY，窗口无处可显示 → 这次按 headless 跑（用 WebUI 管理）" >&2
        echo "[gui] 想在桌面看到窗口：在有图形界面的终端里 qiancao mode gui" >&2
        exec ./AppRun --headless
    fi
    exec ./AppRun
fi

# ── 无界面：只跑后台 ──
if [ "$MODE" = headless ]; then
    exec ./AppRun --headless
fi

# ── vnc：虚拟屏 + 窗口管理器 + 主程序 + x11vnc ──
export DISPLAY="${QIANCAO_DISPLAY:-:99}"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/tmp/runtime-$(id -u)}"
GEOM="${QIANCAO_GEOM:-1600x900x24}"
VPORT="${QIANCAO_VNC_PORT:-5900}"

# 缺哪个装哪个（一次装全，别一个一个 break 出来）
MISSING=""
for b in Xvfb openbox x11vnc; do
    command -v "$b" > /dev/null 2>&1 || MISSING="$MISSING $b"
done
if [ -n "$MISSING" ]; then
    echo "[vnc] 缺$MISSING，尝试安装..."
    SUDO=""
    [ "$(id -u)" -ne 0 ] && SUDO="sudo"
    if command -v apt-get > /dev/null 2>&1; then
        $SUDO apt-get update -qq || true
        $SUDO env DEBIAN_FRONTEND=noninteractive apt-get install -y xvfb openbox x11vnc || {
            echo "[vnc] 装不上：请手动安装 xvfb openbox x11vnc" >&2
            exit 1
        }
    else
        echo "[vnc] 不是 apt 系系统，请手动安装：xvfb openbox x11vnc" >&2
        exit 1
    fi
fi

# 上一轮没死干净会占着端口/屏幕，先清（按路径匹配，别 pkill -x：管理脚本也叫 qiancao）
pkill -f "^$HERE/qiancao( |\$)" 2> /dev/null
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

# 输出两路都要留：journald / 日志文件（journalctl -u qiancao 或 tail -f svc/qiancao.log 看）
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

# 主程序退出 → 整个会话退出 → systemd / 守护脚本 5 秒后重拉
while kill -0 "$APP_PID" 2> /dev/null; do
    sleep 2
done
kill "$VNC_PID" 2> /dev/null
pkill -f "Xvfb $DISPLAY" 2> /dev/null
exit 1
EOS

    # 没有 systemd 时的守护：崩了 5 秒重拉，连续秒退 5 次就停下并留下报错
    cat > "$APP_DIR/svc/qiancao-supervise.sh" <<'EOS'
#!/bin/bash
# 纯白铃后台守护（install.sh 生成）：只在没有 systemd 的机器上用
# 等价于 systemd 的 Restart=always + RestartSec=5
HERE=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)
PIDFILE="$HERE/svc/supervise.pid"
echo $$ > "$PIDFILE"
FAIL=0
cleanup() {
    rm -f "$PIDFILE"
    exit 0
}
trap cleanup TERM INT

while :; do
    START=$(date +%s)
    "$HERE/svc/qiancao-run.sh"
    RC=$?
    END=$(date +%s)
    LIVE=$((END - START))
    [ "$RC" -eq 0 ] && RC=1
    if [ "$LIVE" -lt 10 ]; then FAIL=$((FAIL + 1)); else FAIL=0; fi
    echo "[supervise] $(date '+%F %T') 程序退出 rc=$RC（存活 ${LIVE}s），5 秒后重启（连续秒退 $FAIL/5）"
    if [ "$FAIL" -ge 5 ]; then
        echo "[supervise] 连续 5 次一启动就退出，停止重拉。上面就是报错，修好后执行：qiancao start"
        rm -f "$PIDFILE"
        exit 1
    fi
    sleep 5
done
EOS

    cat > "$APP_DIR/AppRun-nogui" <<'EOS'
#!/bin/bash
# 不带界面的启动入口（等价于 qiancao-run.sh headless）
exec "$(dirname "$(readlink -f "$0")")/svc/qiancao-run.sh" headless
EOS

    cat > "$APP_DIR/svc/qiancao" <<'EOS'
#!/bin/bash
# 纯白铃服务管理（install.sh 生成）
#   qiancao status | start | stop | restart | log [-f] | url | wait [秒]
#   qiancao mode gui|vnc|headless     切换启动模式并重启
#   qiancao uninstall                 卸载（不删程序目录和 data/）
# 有 systemd 时走 systemctl，没有就自己管 pid —— 两条路的用法一模一样。
APP_DIR="__APP_DIR__"
UNIT=qiancao.service
MODE_FILE="$APP_DIR/svc/mode"
LOG="$APP_DIR/svc/qiancao.log"
PIDFILE="$APP_DIR/svc/supervise.pid"

SUDO=""
[ "$(id -u)" -ne 0 ] && SUDO="sudo"

HAS_SYSTEMD=0
if [ -d /run/systemd/system ] && command -v systemctl > /dev/null 2>&1; then
    HAS_SYSTEMD=1
fi

# ⚠ 进程名坑（踩过）：本管理脚本叫 qiancao，主程序也叫 qiancao，/usr/local/bin/qiancao
# 还就是它的副本 —— `pgrep -x qiancao` 会把脚本自己算成「程序已在运行」（于是 start
# 直接跳过、永远没有日志），`pkill -x qiancao` 更会把正在执行 stop 的脚本自己杀掉。
# 一律按主程序的绝对路径匹配。
APP_BIN="$APP_DIR/qiancao"
app_pids() { pgrep -f "^$APP_BIN( |\$)" 2> /dev/null || true; }

urls() {
    {
        if [ "$HAS_SYSTEMD" -eq 1 ]; then
            $SUDO journalctl -u "$UNIT" --no-pager -o cat 2> /dev/null || true
        fi
        [ -f "$LOG" ] && tail -n 500 "$LOG" 2> /dev/null
        [ -f /tmp/qiancao.log ] && tail -n 200 /tmp/qiancao.log 2> /dev/null
    } | grep -oE 'https?://[^ ]*token=[A-Za-z0-9_-]+' | awk '!seen[$0]++' || true
}

bg_running() { [ -n "$(app_pids)" ]; }

bg_start() {
    if bg_running; then
        echo "已经在运行（pid $(app_pids | tr '\n' ' ')）"
        return 0
    fi
    # 安装目录被源码树盖掉过（典型：rsync 源码到 ~/qiancao，把 svc/ 一起删了）。
    # 不先判断的话 setsid 只甩一句 "No such file or directory"，看不出是脚本丢了。
    if [ ! -x "$APP_DIR/svc/qiancao-supervise.sh" ] || [ ! -x "$APP_DIR/svc/qiancao-run.sh" ]; then
        echo "启动器缺失：$APP_DIR/svc/ 里没有 qiancao-supervise.sh / qiancao-run.sh" >&2
        echo "  这个目录大概被源码树覆盖了（rsync 把 svc/ 删掉了）。重跑安装脚本即可重建：" >&2
        echo "    bash /tmp/linux_ins.sh          # 只覆盖程序文件，data/ 不动" >&2
        echo "  编译新版本后只替换二进制，别用 rsync 覆盖安装目录：" >&2
        echo "    cp -f $APP_DIR/build/qiancao $APP_DIR/qiancao && qiancao restart" >&2
        return 1
    fi
    mkdir -p "$APP_DIR/svc"
    : >> "$LOG"
    setsid "$APP_DIR/svc/qiancao-supervise.sh" >> "$LOG" 2>&1 < /dev/null &
    sleep 2
    if bg_running || [ -f "$PIDFILE" ]; then
        echo "已在后台启动，日志：$LOG"
        echo "  看实时日志：qiancao log -f"
        return 0
    fi
    echo "启动失败，日志末尾：" >&2
    tail -n 30 "$LOG" >&2
    return 1
}

bg_stop() {
    if [ -f "$PIDFILE" ]; then
        local p
        p=$(cat "$PIDFILE" 2> /dev/null || echo "")
        # 守护是 setsid 起的 → 它的 pid 就是进程组号；对整组发信号才能把
        # AppRun 后台那个 curl（76MB ffmpeg）一起收掉，否则主程序死了它还在偷跑流量
        if [ -n "$p" ]; then
            kill -TERM "-$p" 2> /dev/null || kill -TERM "$p" 2> /dev/null || true
        fi
        rm -f "$PIDFILE"
    fi
    pkill -f "^$APP_BIN( |\$)" 2> /dev/null || true
    pkill -f 'x11vnc' 2> /dev/null || true
    pkill -f 'Xvfb :' 2> /dev/null || true
    pkill -f 'ffmpeg-linux-x64' 2> /dev/null || true # 后台下载 ffmpeg 的 curl
    # 等它真死透再返回，否则 restart 时新实例会被"已经在运行"挡回去
    local n=0
    while [ -n "$(app_pids)" ] && [ "$n" -lt 10 ]; do
        sleep 1
        n=$((n + 1))
        if [ "$n" -eq 4 ]; then pkill -9 -f "^$APP_BIN( |\$)" 2> /dev/null || true; fi
    done
    echo "已停止"
}

case "${1:-status}" in
    status)
        if [ "$HAS_SYSTEMD" -eq 1 ]; then
            $SUDO systemctl status "$UNIT" --no-pager -l || true
        elif bg_running; then
            echo "运行中：pid $(app_pids | tr '\n' ' ')"
        else
            echo "未运行（启动：qiancao start）"
        fi
        printf '模式: %s\n' "$(cat "$MODE_FILE" 2> /dev/null || echo 未知)"
        printf '目录: %s\n' "$APP_DIR"
        printf '日志: %s\n' "$LOG"
        if [ "$HAS_SYSTEMD" -eq 0 ] && [ -f "$LOG" ]; then
            printf '\n--- 日志末尾 15 行 ---\n'
            tail -n 15 "$LOG"
        fi
        ;;
    start)
        if [ "$HAS_SYSTEMD" -eq 1 ]; then
            $SUDO systemctl start "$UNIT"
        else
            bg_start
        fi
        ;;
    stop)
        if [ "$HAS_SYSTEMD" -eq 1 ]; then
            $SUDO systemctl stop "$UNIT"
        else
            bg_stop
        fi
        ;;
    restart)
        if [ "$HAS_SYSTEMD" -eq 1 ]; then
            $SUDO systemctl restart "$UNIT"
        else
            bg_stop
            sleep 1
            bg_start
        fi
        ;;
    log)
        if [ "$HAS_SYSTEMD" -eq 1 ]; then
            if [ "${2:-}" = "-f" ]; then
                $SUDO journalctl -u "$UNIT" -f -o cat
                exit 0
            fi
            $SUDO journalctl -u "$UNIT" -n 80 --no-pager -o cat || true
        fi
        if [ -f "$LOG" ]; then
            if [ "${2:-}" = "-f" ]; then
                exec tail -n 80 -f "$LOG"
            fi
            printf '\n--- %s（末尾 80 行）---\n' "$LOG"
            tail -n 80 "$LOG"
        elif [ "$HAS_SYSTEMD" -eq 0 ]; then
            echo "还没有日志：$LOG（程序没启动过？qiancao start）" >&2
        fi
        if [ -f /tmp/qiancao.log ]; then
            printf '\n--- /tmp/qiancao.log（末尾 40 行）---\n'
            tail -n 40 /tmp/qiancao.log
        fi
        ;;
    url)
        OUT=$(urls)
        if [ -z "$OUT" ]; then
            echo "还没拿到地址：可能仍在下载补全包（qiancao log -f 看进度）" >&2
            echo "headless 启动成功后会自动打印 WebUI 地址；gui/vnc 请在窗口里点【设置 → 复制聊天室链接】" >&2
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
            if [ -n "$(app_pids)" ]; then
                ALIVE=$((ALIVE + 1))
                if [ "$ALIVE" -ge 2 ]; then
                    MODE=$(cat "$MODE_FILE" 2> /dev/null || echo "?")
                    case "$MODE" in
                        headless) echo "进程在跑，但还没打印 WebUI 地址（可能正在下载补全包）：qiancao log -f" >&2 ;;
                        vnc) echo "已启动（vnc）：VNC 在 127.0.0.1:5900，走 SSH 隧道连；WebUI 链接在窗口里【设置 → 复制聊天室链接】" >&2 ;;
                        gui) echo "已启动（gui）：窗口应该已经出现在桌面。没出现就看 qiancao log" >&2 ;;
                        *) echo "已启动（模式 $MODE）" >&2 ;;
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
        echo "模式已切换为 $2，重启..."
        if [ "$HAS_SYSTEMD" -eq 1 ]; then
            $SUDO systemctl restart "$UNIT"
        else
            bg_stop > /dev/null
            sleep 1
            bg_start
        fi
        ;;
    uninstall)
        if [ "$HAS_SYSTEMD" -eq 1 ]; then
            $SUDO systemctl disable --now "$UNIT" 2> /dev/null || true
            $SUDO rm -f "/etc/systemd/system/$UNIT"
            $SUDO systemctl daemon-reload
        else
            bg_stop > /dev/null
        fi
        $SUDO rm -f /usr/local/bin/qiancao "$HOME/.local/bin/qiancao" 2> /dev/null
        echo "已卸载。程序目录和 data/ 保留：$APP_DIR"
        ;;
    *)
        sed -n '2,6p' "$0" | sed 's/^# \{0,1\}//'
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
    chmod +x "$APP_DIR/svc/qiancao-run.sh" "$APP_DIR/svc/qiancao" \
        "$APP_DIR/svc/qiancao-supervise.sh" "$APP_DIR/AppRun-nogui"
}

write_launcher

# ---------- 装管理命令（两种环境都必须装，否则 qiancao: command not found） ----------
CMD_PATH=""
install_cmd() {
    local src="$APP_DIR/svc/qiancao"
    local dst=/usr/local/bin/qiancao
    if [ -z "$SUDO" ]; then
        if cp -f "$src" "$dst" 2> /dev/null; then
            chmod 755 "$dst"
            CMD_PATH=$dst
            return 0
        fi
    else
        # 先不打扰用户：root 或 sudo 凭据还在缓存里就不用输密码
        if $SUDO -n cp -f "$src" "$dst" 2> /dev/null; then
            $SUDO -n chmod 755 "$dst" 2> /dev/null || true
            CMD_PATH=$dst
            return 0
        fi
        echo "需要一次 sudo 密码，把 qiancao 命令装到 /usr/local/bin（只这一次）"
        if $SUDO cp -f "$src" "$dst"; then
            $SUDO chmod 755 "$dst"
            CMD_PATH=$dst
            return 0
        fi
    fi
    # 兜底：装到 ~/.local/bin（Ubuntu/Debian 默认在 PATH 里）
    mkdir -p "$HOME/.local/bin"
    cp -f "$src" "$HOME/.local/bin/qiancao"
    chmod 755 "$HOME/.local/bin/qiancao"
    CMD_PATH="$HOME/.local/bin/qiancao"
}
install_cmd
CMD_DIR=$(dirname "$CMD_PATH")
case ":$PATH:" in
    *":$CMD_DIR:"*) ;;
    *) warn "qiancao 装到了 $CMD_DIR，但不在当前 PATH。加一下：export PATH=\"$CMD_DIR:\$PATH\"" ;;
esac
info "管理命令：$CMD_PATH"

# ---------- 注册服务 / 后台守护 ----------
if [ "$HAS_SYSTEMD" -eq 1 ]; then
    info "注册 systemd 服务..."
    $SUDO cp -f "$APP_DIR/svc/qiancao.service" /etc/systemd/system/qiancao.service
    $SUDO systemctl daemon-reload
    if [ "$AUTO_START" -eq 1 ]; then
        $SUDO systemctl enable --now qiancao.service
    else
        $SUDO systemctl enable qiancao.service
    fi
    info "服务已注册：qiancao.service（开机自启 + 崩溃 5 秒自动重拉）"
else
    warn "这台机器没有 systemd（WSL / 容器 / 精简系统），改用自带后台守护进程"
    warn "  区别只有一个：不会随开机自动启动，重启机器后手动执行 qiancao start"
    if [ "$AUTO_START" -eq 1 ]; then
        "$APP_DIR/svc/qiancao" start || warn "后台启动没成功，看 $APP_DIR/svc/qiancao.log"
    fi
fi

if [ "$AUTO_START" -eq 0 ]; then
    info "已指定 --no-start。以后启动：qiancao start（或 $APP_DIR/AppRun-nogui）"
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
    if [ -x "$CTL" ]; then
        info "等待程序启动（首次要下补全包；实时输出看 qiancao log -f）"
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

printf '管理命令（%s）：\n  qiancao status    状态 + 日志末尾\n  qiancao log -f    实时日志\n  qiancao url       打印 WebUI 地址\n  qiancao restart   重启\n  qiancao mode vnc  切换模式（gui / vnc / headless）\n' "$CMD_PATH"
