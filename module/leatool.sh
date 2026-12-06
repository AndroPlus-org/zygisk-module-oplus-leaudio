#!/system/bin/sh
# Run the LE Audio helper with Bluetooth privileges (root or system uid).
#   sh leatool.sh list
#   sh leatool.sh connect <MAC>
#   sh leatool.sh connect-all
#   sh leatool.sh classic-off <MAC> | classic-on <MAC>
#   sh leatool.sh policy <MAC> <profileId> <value>
export PATH=/system/bin:/system/xbin:/data/adb/ksu/bin:$PATH
MODDIR=${0%/*}
SRC="$MODDIR/bin/leatool.dex"
# A world-readable copy also works for the system uid, which cannot traverse /data/adb.
DEX=/data/local/tmp/zygisk-oplus-leaudio.dex

case "$(id -u)" in
  0)
    cp -f "$SRC" "$DEX" && chmod 0644 "$DEX"
    # Root scripts may start in a mount namespace without /apex; use init's.
    if [ "$(readlink /proc/self/ns/mnt)" != "$(readlink /proc/1/ns/mnt)" ]; then
      exec nsenter -t 1 -m -- /system/bin/sh -c \
        "CLASSPATH='$DEX' exec app_process /system/bin LeaTool $*"
    fi
    CLASSPATH="$DEX" exec app_process /system/bin LeaTool "$@"
    ;;
  1000)
    [ -r "$DEX" ] || DEX="$SRC"
    CLASSPATH="$DEX" exec app_process /system/bin LeaTool "$@"
    ;;
  *)
    exec su -c "sh '$0' $*"
    ;;
esac
