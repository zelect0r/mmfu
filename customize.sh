#!/system/bin/sh
# Keep user configuration across updates. Do not use exit: this file is sourced.

CFG="$MODPATH/config"
EXAMPLE="$MODPATH/config.example"

if [ ! -f "$CFG" ] && [ -f "$EXAMPLE" ]; then
    cp "$EXAMPLE" "$CFG"
fi
if [ -f "$CFG" ]; then
    chmod 0600 "$CFG"
fi

for script in "$MODPATH/post-fs-data.sh" "$MODPATH/tools/diagnose.sh" "$MODPATH/tools/webui.sh"; do
    if [ -f "$script" ]; then
        chmod 0755 "$script"
    fi
done

if command -v ui_print >/dev/null 2>&1; then
    ui_print "- Mount Mask For Userspace installed"
    ui_print "- Config: /data/adb/modules/mmfu/config"
fi
