#!/system/bin/sh
# Mount Mask For Userspace diagnose helper. Run as root:
#   su -c /data/adb/modules/mmfu/tools/diagnose.sh
# Prints mount tables for the configured target packages and the shared
# zygote/shell namespaces. Read-only, it never unmounts anything.

CFG="/data/adb/modules/mmfu/config"
TOKENS='rvhc|morphe|magisk|apatch|kernelsu|ksu|/data/adb|opcamera|lsposed|riru'

TARGETS=$(grep '^targets=' "$CFG" 2>/dev/null | cut -d= -f2)
[ -z "$TARGETS" ] && TARGETS="com.eltavine.duckdetector"

echo "Mount Mask For Userspace diagnose"
echo "config: $CFG"
echo "targets: $TARGETS"
echo

for pkg in $(printf '%s' "$TARGETS" | tr ',' ' '); do
    echo "=== $pkg ==="
    found=0
    for d in /proc/[0-9]*; do
        cmd=$(tr '\0' ' ' < "$d/cmdline" 2>/dev/null) || continue
        case "$cmd" in
            "$pkg"|"$pkg":*|"$pkg"_*) ;;
            *) continue ;;
        esac
        found=1
        pid=${d##*/}
        echo "PID=$pid NS=$(readlink "$d/ns/mnt" 2>/dev/null)"
        echo "mountinfo lines: $(wc -l < "$d/mountinfo" 2>/dev/null)"
        grep -iE "$TOKENS" "$d/mountinfo" 2>/dev/null | head -20
        echo
    done
    [ "$found" -eq 0 ] && echo "no running process"
done

echo "=== zygote ==="
for d in /proc/[0-9]*; do
    cmd=$(tr '\0' ' ' < "$d/cmdline" 2>/dev/null) || continue
    case "$cmd" in
        zygote*|/system/bin/zygote*|app_process*zygote*) ;;
        *) continue ;;
    esac
    pid=${d##*/}
    echo "PID=$pid NS=$(readlink "$d/ns/mnt" 2>/dev/null) CMD=$cmd"
    grep -iE "$TOKENS" "$d/mountinfo" 2>/dev/null | head -10
    echo
done

echo "=== shell/self ==="
echo "NS=$(readlink /proc/self/ns/mnt)"
grep -iE "$TOKENS" /proc/self/mountinfo 2>/dev/null | head -20
