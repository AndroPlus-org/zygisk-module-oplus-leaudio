#!/system/bin/sh
# Action button (Magisk / KernelSU): show the patch status and reconnect LE Audio earbuds.
MODDIR=${0%/*}
STATUS=/data/misc/bluetooth/zygisk-oplus-leaudio.status
BT=$(pidof com.android.bluetooth)
echo "Bluetooth pid: ${BT:-not running}"
if grep -qx "pid=$BT" "$STATUS" 2>/dev/null; then
  sed '1d; s/^/  /' "$STATUS"
else
  echo "  no patch status for this process (reboot, or check that Zygisk is active)"
fi
echo "Connecting LE Audio devices..."
sh "$MODDIR/leatool.sh" connect-all
