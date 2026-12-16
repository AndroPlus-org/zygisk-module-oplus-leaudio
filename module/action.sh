#!/system/bin/sh
# Action button (Magisk / KernelSU): show the patch status, reconnect LE Audio earbuds and,
# when none connects, pair earbuds that are in pairing mode nearby.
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
if sh "$MODDIR/leatool.sh" connect-all; then
  exit 0
fi
echo "Nothing connected. Looking for earbuds in pairing mode..."
sh "$MODDIR/leatool.sh" pair-auto && sh "$MODDIR/leatool.sh" connect-all
