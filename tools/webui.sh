#!/system/bin/sh
# Mount Mask For Userspace WebUI helper. Runs as root via the manager's WebUI bridge.
# All config data is passed as base64 so no user text is ever interpreted by
# the shell. Only known keys and safe character sets are accepted. Comment
# lines (# or ;), blank lines and CRLF line endings are tolerated.

CFG="/data/adb/modules/mmfu/config"
ACTION="$1"
ARG="$2"
TMP="${CFG}.webui.$$"
trap 'rm -f "$TMP"' EXIT

case "$ACTION" in
    get)
        [ -f "$CFG" ] || exit 1
        base64 "$CFG"
        ;;
    set)
        [ -n "$ARG" ] || exit 2
        # Strip CR from CRLF line endings before validation.
        printf '%s' "$ARG" | base64 -d | sed 's/\r$//' > "$TMP" 2>/dev/null || exit 3
        # Reject anything that is not a known key with a safe value.
        # Comment and blank lines are allowed.
        grep -qvE '^(all|log|hide_module_mounts)=(0|1)$|^(targets|skip_packages)=[A-Za-z0-9_.:,-]*$|^[[:space:]]*[#;].*$|^[[:space:]]*$' "$TMP" && exit 4
        for key in all log hide_module_mounts targets skip_packages; do
            grep -q "^${key}=" "$TMP" || exit 5
        done
        chmod 0600 "$TMP"
        chown root:root "$TMP" 2>/dev/null || true
        mv -f "$TMP" "$CFG" || exit 6
        echo OK
        ;;
    *)
        echo "usage: webui.sh get|set <base64>" >&2
        exit 1
        ;;
esac
