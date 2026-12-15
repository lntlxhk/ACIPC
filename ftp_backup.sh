#!/usr/bin/env bash
#
# ACIPC 备份一键脚本
#   打包 port 目录 -> 上传 FTP -> 校验远端大小
#
# 命名规则: portYYYY-MM-DD_N.7z, 当天从 _1 开始递增
#
# 用法:
#   Git Bash 里执行:  ./ftp_backup.sh
#   Windows 双击:     需先把 .sh 关联到 Git Bash
#
set -u

cd "$(dirname "$0")" || exit 1

FTP_HOST="sh2-wts01"
FTP_USER="common"
FTP_PASS="common"

SEVEN_ZIP="/c/Program Files/7-Zip/7z.exe"
[ -x "$SEVEN_ZIP" ] || SEVEN_ZIP="$(command -v 7z || true)"
FTP_EXE="/c/Windows/System32/ftp.exe"

[ -d port ] || { echo "错误: 当前目录没有 port 文件夹"; exit 1; }
[ -n "${SEVEN_ZIP:-}" ] || { echo "错误: 找不到 7z"; exit 1; }
[ -x "$FTP_EXE" ] || { echo "错误: 找不到 ftp.exe"; exit 1; }

# ---------- 1. 计算当天序号 ----------
DATE=$(date +%Y-%m-%d)
SEQ=1
while [ -f "port${DATE}_${SEQ}.7z" ]; do
    SEQ=$((SEQ + 1))
done
PKG="port${DATE}_${SEQ}.7z"

echo "== 备份 $PKG =="

# ---------- 2. 打包 ----------
if ! "$SEVEN_ZIP" a -t7z "$PKG" port > /dev/null; then
    echo "打包失败"
    exit 1
fi

LOCAL_SIZE=$(wc -c < "$PKG" | tr -d ' \r\n')
echo "本地大小: $LOCAL_SIZE 字节"

# ---------- 3. 上传 ----------
# 注意: 必须用 CRLF 行尾, 否则 ftp.exe 会把换行带进用户名/密码
LOG=$(mktemp)
printf '%s\r\n%s\r\n%s\r\n%s\r\n%s\r\n' \
    "$FTP_USER" "$FTP_PASS" "binary" "put $PKG" "bye" \
    | "$FTP_EXE" -v "$FTP_HOST" > "$LOG" 2>&1

if ! grep -q "Transfer complete" "$LOG"; then
    echo "上传失败, FTP 输出:"
    tail -20 "$LOG"
    rm -f "$LOG"
    exit 1
fi
rm -f "$LOG"
echo "上传完成"

# ---------- 4. 校验远端大小 ----------
if command -v python > /dev/null 2>&1; then
    REMOTE_SIZE=$(python -c "
from ftplib import FTP
f = FTP('$FTP_HOST', timeout=20)
f.login('$FTP_USER', '$FTP_PASS')
print(f.size('$PKG'))
f.quit()
" 2>/dev/null | tr -d ' \r\n')

    if [ "$REMOTE_SIZE" = "$LOCAL_SIZE" ]; then
        echo "远端大小: $REMOTE_SIZE 字节  [OK]"
    else
        echo "远端大小: ${REMOTE_SIZE:-未知} 字节  [不一致]"
        exit 1
    fi
else
    echo "提示: 没有 python, 跳过远端校验"
fi

echo "== 完成: $PKG =="
