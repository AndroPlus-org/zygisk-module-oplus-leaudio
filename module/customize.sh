#!/system/bin/sh
# OPlus LE Audio Unlock (Zygisk) installer.

[ "$ARCH" = "arm64" ] || abort "! arm64 only (this device: $ARCH)"

ui_print "- Build: $(getprop ro.build.display.id)"

ZYGISK=false
if [ -n "$KSU" ]; then
  for m in zygisksu zygisknext rezygisk zygisk_next; do
    [ -d "/data/adb/modules/$m" ] && [ ! -f "/data/adb/modules/$m/disable" ] && ZYGISK=true
  done
elif [ "$(magisk --sqlite "SELECT value FROM settings WHERE key='zygisk'" 2>/dev/null)" = "value=1" ]; then
  ZYGISK=true
fi
if [ "$ZYGISK" = true ]; then
  ui_print "- Zygisk detected"
else
  ui_print "! Zygisk was not detected. Enable Zygisk (Magisk) or install ZygiskNext (KernelSU)."
fi

OLD=/data/adb/modules/oplus-leaudio-unlock
if [ -d "$OLD" ] && [ ! -f "$OLD/disable" ] && [ ! -f "$OLD/remove" ]; then
  ui_print "! The file-patching module (oplus-leaudio-unlock) is also enabled."
  ui_print "! Remove it: this module patches the same library in memory."
fi

set_perm_recursive "$MODPATH/zygisk" 0 0 0755 0644
set_perm "$MODPATH/bin/leatool.dex" 0 0 0644
set_perm "$MODPATH/leatool.sh" 0 0 0755
set_perm "$MODPATH/action.sh" 0 0 0755
set_perm "$MODPATH/service.sh" 0 0 0755

ui_print "- Reboot, then pair the earbuds again (both LE entries)."
ui_print "- Patch result: logcat -s OplusLeaUnlock"
