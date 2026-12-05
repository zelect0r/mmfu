# Mount Mask For Userspace

![](./assets/banner.webp)

*Release 2.0.*

> **MMRL:** Please use [MMRL v34016](https://github.com/MMRLApp/MMRL/releases/tag/v34016) with [ZAMR](https://github.com/zelect0r/zamr) (MMRL base URL: https://zelect0r.github.io/zamr/). Other MMRL versions are currently broken.

A very small Zygisk module that installs **no hooks**. It sets
`zygisk::FORCE_DENYLIST_UNMOUNT` for every app process that is not listed in
`skip_packages`. A root companion waits for the app to switch to its private
mount namespace and removes clearly module-owned mounts there (RVHC/Morphe
binds, hybrid overlays, `/data/adb/modules`, Magisk/APatch/KSU/LSPosed/Riru
paths). The companion reads the config itself, so changes take effect without a
rebuild - also for additional users/profiles. Afterwards the module unloads
itself from the app process.

**The default is `all=1`:** every already installed and every newly installed
app is cleaned on start unless it is protected. That means module-owned mounts
can no longer be read from that app's own mountinfo.

## Scope

Mount Mask For Userspace is **not a root-hiding solution**. It only removes
mount-based module traces from an app's *private* mount namespace:

- Every app that is not listed in `skip_packages` is cleaned automatically on
  start — no per-app deny/exclude list to maintain. This is the main difference
  from Magisk DenyList, APatch Exclude or KernelSU exclude/unmount profiles.
- The module works next to those mechanisms. It does not write or modify the
  manager's own deny/exclude lists (except the documented APatch self-heal of
  the Duck Detector entry).

What it does **not** do:

- It does not hide properties, files, SELinux context or process state, and it
  does not influence Play Integrity or TEE attestation.
- It only affects the app's own view (`/proc/self/mountinfo`). Detectors that
  read other processes' mount tables or global/shared overlays will still find
  module traces.
- It does not remove the mounts system-wide — modules stay active for every app
  that is skipped or that runs in a shared namespace.

## Limitations

- It does **not touch global/shared namespaces** (`init`, zygote). Overlays there
  remain visible to everyone. A detector that deliberately reads other
  processes' mount tables or protected apps (camera, YouTube/Music) will still
  find something.
- It does not help against Play Integrity, SELinux queries, TEE, or properties.
- **Compatibility:** Tested only on OnePlus KB2003 / Android 17 / **APatch** /
  **ZygiskNext 1.5.3** (`880-22a1bf5-release`). The module only uses the Zygisk
  API and should also work with the ZygiskNext variant on **Magisk** and
  **KernelSU**, but that is **not verified**. Without ZygiskNext (or without the
  ZygiskNext-KSU variant on KernelSU), the module is not loaded at all. Magisk's
  built-in Zygisk is untested. `FORCE_DENYLIST_UNMOUNT` may behave differently
  there.
- **APatch-specific:** `post-fs-data.sh` self-heals the Duck Detector Exclude
  entry in `/data/adb/ap/package_config` and does nothing else. That file is
  APatch-only, on Magisk/KernelSU it is absent and the script simply exits with
  `exit 0`. This does **not** mean those roots have no exclusion mechanism -
  Magisk has its DenyList, KernelSU has app exclude/unmount profiles, and
  ZygiskNext maintains its own denylist. Configure the mechanism of your root
  manager separately if needed, this module does not write those files.
- If an exotic camera/launcher package is missing from `skip_packages`, only that
  app loses its module overlays. No bootloop is expected.
- **Functional module content:** with `all=1`, *every* app loses module-owned
  mounts — including apps that intentionally use module content such as
  hosts-based ad blocking, systemless fonts or locale packs. If you want such
  features to keep working inside an app, add that app to `skip_packages`.
- **Cost per app start:** each non-skipped app briefly talks to the root
  companion; target apps may wait up to ~5 seconds (worst case) for their
  private mount namespace before the acknowledgement arrives.
- **No private namespace:** if a device/ROM does not create a private mount
  namespace for apps, the module safely skips the cleanup instead of touching
  shared namespaces.

## Why Mount Mask For Userspace uses no hooks

Inline hooks on `read()` do not help against raw syscall readers and cause an
additional `Memory` danger with Duck Detector (ShadowHook trampoline, RW-X
mappings, modified function prologues). Denylist unmount actually removes the
mount entries from the app's view.

## Configuration

File: `/data/adb/modules/mmfu/config`

- `all=1` (default): every app except `skip_packages` is cleaned. This includes
  apps that use module content on purpose (e.g. hosts-based ad blocking) — see
  [Limitations](#limitations).
- `all=0`: only the packages in `targets` are cleaned (old narrow mode).
- `hide_module_mounts=1` (default): the companion removes module-owned mounts in
  the private namespace. `0` disables this part.
- `targets=com.eltavine.duckdetector`: fallback target for `all=0`. Child
  processes such as `pkg:sandboxed_process0` match automatically.
- `skip_packages`: protected are root managers/Termux, YouTube + YouTube Music
  (Morphe), SystemUI/launcher, and common camera packages from several vendors
  (AOSP/Pixel, Samsung, OnePlus, Oppo/ColorOS, Xiaomi, Huawei, Vivo, Motorola,
  Asus).
- `log=1`: debug output under the `MountUnveil` tag in logcat (temporary, not for
  normal use). The tag is kept stable for logcat filtering.

Diagnose (as root):
`su -c /data/adb/modules/mmfu/tools/diagnose.sh`

## WebUI

The module ships a small WebUI at `webroot/index.html`. Open it from the manager
(APatch/KernelSU/Magisk/MMRL - depending on which JS bridge the manager provides:
`ksu.exec`, `apatch.exec`, `magisk.exec`, `mmrl.exec` or `kernelsu.exec`). There you can:

- toggle `all`, `hide_module_mounts`, and `log`,
- edit `targets` and `skip_packages`,
- add your own, not-yet-recognized camera/launcher package names to
  `skip_packages` with one click,
- restore the release defaults with **Release Default**,
- switch the whole UI with the **🌐 language button** at the top right: English,
  German, French, Spanish, Russian, Polish, Chinese, Danish, Finnish, Greek,
  Italian, Japanese, Dutch, Czech, Hindi, Arabic, Brazilian Portuguese,
  Indonesian, Korean, Turkish, Swedish, Norwegian and Ukrainian. It follows the
  system/WebView language by default and remembers a manual choice.
  **Auto (system)** restores automatic detection. The menu uses
  the shared `webroot/i18n.js` helper, each module keeps
  its own dictionary. Arabic switches the WebUI to right-to-left layout.
- switch the **theme** (Dark / Light / AMOLED) and the **accent color**
  (16 Material colors) with the buttons next to the language menu. Both are
  remembered per device.

All input is validated in the browser and passed as **Base64** to
`tools/webui.sh`. The script checks keys and allowed characters again and writes
the config atomically with `0600 root:root`, so a package name can never be
interpreted as shell code. The WebUI is **not tested with every manager** - if no
bridge is found, edit the config directly:
`su -c 'vi /data/adb/modules/mmfu/config'`.

Package names match exactly or with a `pkg:child` / `pkg_helper` suffix. An entry
like `com.oneplus.camera` therefore does **not** automatically cover
`com.oneplus.camera.service`, such names must be added separately.

## Installation

The module ID is `mmfu`, so all runtime paths live under
`/data/adb/modules/mmfu/`. Only the filename is abbreviated, the module name is
spelled out as **Mount Mask For Userspace**.

- **APatch:** `/data/adb/apd module install /path/to/mmfu-v2.0.zip`
- **Magisk / KernelSU:** install the ZIP through the respective manager.
- Reboot afterwards. The module requires ZygiskNext (the ZygiskNext-KSU variant
  on KernelSU). If you used an older mount-hiding module, disable/remove it
  beforehand. Mount Mask For Userspace replaces it.
- On APatch the Exclude entry for Duck Detector is self-healed at boot if
  missing. On Magisk/KernelSU you may need to maintain the DenyList separately.

## Testing with Duck Detector

For a clear before/after comparison, run a Duck Detector report
(`com.eltavine.duckdetector`) **before** installing/updating this module and
another one **after** the reboot. Compare the **Mount** section: the
module-owned mounts (RVHC/Morphe binds, `/data/adb/...`, Magisk/APatch/KSU/
LSPosed/Riru paths) should disappear from Duck Detector's own mountinfo.

Keep the APatch Exclude entry for Duck Detector enabled. Overlays in global or
shared namespaces can still show up in the report (see
[Limitations](#limitations)) so a remaining critical finding there does not
automatically mean the module is not working.

https://github.com/eltavine/Duck-Detector-Refactoring/releases

![Duck Detector report with Mount Mask For Userspace active](./Screenshot_20261129-165501_Duck%20Detector.png)

## Changelog

**v2.0**

- Rebuilt binaries from the current sources.
- Fixed the config path (`/data/adb/modules/mmfu/config`), so WebUI edits now
  actually take effect.
- Fixed `hide_module_mounts=0` not disabling the forced denylist unmount.
- Fixed the companion acknowledgement timeout mismatch, SIGPIPE handling and
  fork error handling.
- Material Design WebUI (rdes style): dark/light/AMOLED themes, 16 accent
  colors, 23 languages. Language switch now also refreshes theme/accent labels
  and placeholders.
- `webui.sh` now tolerates comments, blank lines and CRLF, and cleans up its
  temporary file.
- New `Scope` and `Limitations` documentation.

## Support

If you find Mount Mask For Userspace useful and would like to support its
development:

[☕️ Support zelect0r/mmfu on Ko-fi](https://ko-fi.com/zelect0r)

## License

Copyright (C) 2026 zelect0r

Licensed under the GNU General Public License v3.0 or later.
