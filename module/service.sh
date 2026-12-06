#!/system/bin/sh
# After boot: make sure com.android.bluetooth runs with the in-memory patch, then
# connect bonded LE Audio earbuds (ColorOS only auto-connects on Targeted Announcements).
#
# With a root that starts after zygote (e.g. a temporary root), Zygisk may only reach
# processes forked later. If the running Bluetooth process wrote no patch status,
# restart it once so it is forked again with the module loaded.
export PATH=/system/bin:/system/xbin:/data/adb/ksu/bin:$PATH
MODDIR=${0%/*}
LOG=$MODDIR/service.log
LOCK=/dev/zygisk-oplus-leaudio.lock
STATUS=/data/misc/bluetooth/zygisk-oplus-leaudio.status

log() { echo "$(date '+%m-%d %H:%M:%S') $*" >> "$LOG"; }

mkdir "$LOCK" 2>/dev/null || exit 0
: > "$LOG"

RESTARTED=false
STABLE=0
LAST_BT=
for i in $(seq 1 120); do
  sleep 5
  [ "$(getprop sys.boot_completed)" = "1" ] || continue
  BT=$(pidof com.android.bluetooth)
  if [ -z "$BT" ] || [ "$BT" != "$LAST_BT" ]; then
    LAST_BT=$BT
    STABLE=0
    continue
  fi
  STABLE=$((STABLE + 1))
  [ "$STABLE" -ge 4 ] || continue

  if ! grep -qx "pid=$BT" "$STATUS" 2>/dev/null; then
    if [ "$RESTARTED" = false ]; then
      log "bluetooth pid $BT has no patch status; restarting it once"
      RESTARTED=true
      kill "$BT"
      LAST_BT=
      STABLE=0
      continue
    fi
    log "bluetooth pid $BT still has no patch status (is Zygisk active?)"
  else
    log "patch status of bluetooth pid $BT:"
    sed 's/^/  /' "$STATUS" >> "$LOG"
  fi
  log "$(sh "$MODDIR/leatool.sh" connect-all 2>&1 | tr '\n' ' ')"
  exit 0
done
log "gave up waiting for a stable Bluetooth process"
