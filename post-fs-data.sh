#!/system/bin/sh
# Self-heal the APatch Exclude entry for Duck Detector.
# Runs as root in post-fs-data. Idempotent: does nothing if already present.

PKG="com.eltavine.duckdetector"
CFG="/data/adb/ap/package_config"
PKGLIST="/data/system/packages.list"

[ -f "$CFG" ] || exit 0
grep -q "^${PKG}," "$CFG" && exit 0

UID=$(awk -v pkg="$PKG" '$1 == pkg { print $2; exit }' "$PKGLIST" 2>/dev/null)
[ -n "$UID" ] || exit 0

printf '%s,1,0,%s,0,u:r:untrusted_app:s0\n' "$PKG" "$UID" >> "$CFG"
