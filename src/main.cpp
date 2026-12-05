// Mount Unveil - root-companion based module mount cleanup.
//
// No function hooks and no mount namespace changes inside the app process.
// The app sends its PID, current mount namespace and process name to the root
// companion. The companion applies the live config (all/targets/skip/
// hide_module_mounts) itself, so config edits take effect without a rebuild and
// also cover additional users/profiles. It waits until the app has switched
// into its private mount namespace, enters it with setns(), and detaches only
// clearly module-owned mounts there. It never unmounts anything in a namespace
// shared with zygote or the shell.
//
// Licensed under GPL-3.0-or-later. See LICENSE.

#include <sys/types.h>

#include "zygisk.hpp"

#include <android/log.h>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <sys/mount.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define LOG_TAG "MountUnveil"
static bool g_log = false;
#define LOGD(...)                                                             \
    do {                                                                      \
        if (g_log) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__); \
    } while (0)

namespace {

constexpr const char *kConfigPath = "/data/adb/modules/mmfu/config";
constexpr uint32_t kRequestMagic = 0x4d563301;  // "MV1"

struct Request {
    uint32_t magic;
    int32_t pid;
    char mnt_ns[64];
    char process[128];
};

struct Config {
    bool all = false;
    bool log = false;
    bool hide_module_mounts = true;
    std::vector<std::string> targets = {"com.eltavine.duckdetector"};
    std::vector<std::string> skip = {
            "com.topjohnwu.magisk",
            "io.github.a13e300.ksuwebui",
            "me.weishu.kernelsu",
            "me.bmax.apatch",
            "com.termux",
    };
};

std::string trim(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

bool parse_bool(const std::string &v, bool fallback) {
    if (v == "1" || v == "true" || v == "yes" || v == "on") return true;
    if (v == "0" || v == "false" || v == "no" || v == "off") return false;
    return fallback;
}

std::vector<std::string> split_list(const std::string &v) {
    std::vector<std::string> out;
    size_t p = 0;
    while (p <= v.size()) {
        size_t comma = v.find(',', p);
        if (comma == std::string::npos) comma = v.size();
        std::string item = trim(v.substr(p, comma - p));
        if (!item.empty()) out.push_back(item);
        p = comma + 1;
    }
    return out;
}

Config load_config() {
    Config cfg;
    int fd = ::open(kConfigPath, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return cfg;

    char buf[4096];
    std::string text;
    ssize_t n;
    while ((n = ::read(fd, buf, sizeof(buf))) > 0) text.append(buf, static_cast<size_t>(n));
    ::close(fd);

    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq));
        std::string val = trim(line.substr(eq + 1));

        if (key == "all") cfg.all = parse_bool(val, cfg.all);
        else if (key == "log") cfg.log = parse_bool(val, cfg.log);
        else if (key == "hide_module_mounts" || key == "unmount_overlays")
            cfg.hide_module_mounts = parse_bool(val, cfg.hide_module_mounts);
        else if (key == "targets") cfg.targets = split_list(val);
        else if (key == "skip_packages") cfg.skip = split_list(val);
    }
    return cfg;
}

bool name_matches(const std::string &process, const std::string &pkg) {
    if (process == pkg) return true;
    if (process.size() <= pkg.size()) return false;
    if (process.compare(0, pkg.size(), pkg) != 0) return false;
    // Matches "pkg:service", "pkg_zygote" and other pkg-prefixed helpers.
    return process[pkg.size()] == ':' || process[pkg.size()] == '_';
}

bool in_list(const std::string &process, const std::vector<std::string> &list) {
    for (const auto &entry : list) {
        if (name_matches(process, entry)) return true;
    }
    return false;
}

bool should_hide(const Config &cfg, const std::string &process) {
    if (process.empty()) return false;
    if (cfg.all) return !in_list(process, cfg.skip);
    return in_list(process, cfg.targets);
}

std::string read_mnt_ns(int pid) {
    char path[64];
    std::snprintf(path, sizeof(path), "/proc/%d/ns/mnt", pid);
    char buf[64];
    ssize_t n = ::readlink(path, buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    buf[n] = '\0';
    return std::string(buf);
}

std::string read_comm(int pid) {
    char path[64];
    std::snprintf(path, sizeof(path), "/proc/%d/comm", pid);
    int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    char buf[64];
    ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
    ::close(fd);
    if (n <= 0) return {};
    buf[n] = '\0';
    std::string out(buf);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

std::string read_cmdline(int pid) {
    char path[64];
    std::snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    char buf[4096];
    ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
    ::close(fd);
    if (n <= 0) return {};
    for (ssize_t i = 0; i < n; ++i) {
        if (buf[i] == '\0') buf[i] = ' ';
    }
    buf[n] = '\0';
    return trim(std::string(buf));
}

bool is_zygote_process(const std::string &comm, const std::string &cmdline) {
    if (comm == "zygote" || comm == "zygote64" || comm == "zygote32") return true;

    size_t end = cmdline.find(' ');
    std::string first = cmdline.substr(0, end);
    // Do not match app-owned processes such as com.example_zygote here.
    if (first == "zygote" || first == "zygote64" || first == "zygote32" ||
        first == "/system/bin/zygote" || first == "/system/bin/zygote64" ||
        first == "/system/bin/zygote32" || first == "webview_zygote" ||
        first == "/system/bin/webview_zygote") {
        return true;
    }
    // app_process is used as zygote on some devices, require a zygote argument.
    if (first == "app_process" || first == "app_process64" || first == "app_process32") {
        return cmdline.find("zygote") != std::string::npos;
    }
    return false;
}

// Namespaces we must never modify: the root companion/init namespace and the
// real zygote namespaces. Anything else is an app-owned namespace.
std::vector<std::string> shared_mnt_namespaces() {
    std::vector<std::string> out;
    auto add = [&](const std::string &ns) {
        if (ns.empty()) return;
        for (const auto &existing : out) {
            if (existing == ns) return;
        }
        out.push_back(ns);
    };

    add(read_mnt_ns(static_cast<int>(::getpid())));
    add(read_mnt_ns(1));

    DIR *dir = ::opendir("/proc");
    if (dir == nullptr) return out;
    while (dirent *entry = ::readdir(dir)) {
        const char *name = entry->d_name;
        if (name[0] < '0' || name[0] > '9') continue;
        int pid = std::atoi(name);
        if (pid <= 0) continue;
        std::string comm = read_comm(pid);
        std::string cmdline = read_cmdline(pid);
        if (is_zygote_process(comm, cmdline)) {
            add(read_mnt_ns(pid));
        }
    }
    ::closedir(dir);
    return out;
}

bool is_shared_namespace(const std::string &ns, const std::vector<std::string> &shared) {
    for (const auto &candidate : shared) {
        if (candidate == ns) return true;
    }
    return false;
}

void send_ack(int client) {
    ::signal(SIGPIPE, SIG_IGN);
    const char ack = 'A';
    ssize_t ignored = ::write(client, &ack, 1);
    (void) ignored;
    ::close(client);
}

void ack_and_exit(int client) {
    send_ack(client);
    ::_exit(0);
}

std::vector<std::string> split_lines(const std::string &text) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        out.push_back(text.substr(pos, end - pos));
        pos = end + 1;
    }
    return out;
}

// Only detach mounts which are clearly module-owned. Everything else is left
// alone, so no normal Android mount can be removed by mistake.
bool is_module_mount(const std::string &line, std::string &mountpoint) {
    size_t dash = line.find(" - ");
    if (dash == std::string::npos) return false;

    const std::string left = line.substr(0, dash);
    const std::string right = line.substr(dash + 3);

    size_t pos = 0;
    std::vector<std::string> fields;
    while (pos <= left.size()) {
        size_t sp = left.find(' ', pos);
        if (sp == std::string::npos) sp = left.size();
        fields.push_back(left.substr(pos, sp - pos));
        pos = sp + 1;
    }
    // mountinfo: id parent major:minor root mountpoint options... - fstype ...
    if (fields.size() < 5) return false;
    mountpoint = fields[4];

    // Hybrid Mount overlays from the camera module.
    if (mountpoint == "/vendor/lib" || mountpoint == "/vendor/lib64") {
        return right.compare(0, 8, "overlay ") == 0 &&
               right.find("opcamera_8t_9r") != std::string::npos;
    }

    // RVHC bind mounts, e.g. /adb/rvhc/youtube-morphe-jhc.apk -> base.apk.
    if (mountpoint.compare(0, 10, "/data/app/") == 0) {
        return line.find("youtube-morphe-jhc") != std::string::npos ||
               line.find("/adb/rvhc/") != std::string::npos ||
               line.find("rvhc") != std::string::npos;
    }

    // Other clearly root-manager/module-owned mounts. These tokens are
    // specific enough that ordinary Android mounts cannot match them.
    static const char *kModuleTokens[] = {
            "/data/adb/modules/",
            "/.magisk",
            "/data/adb/magisk",
            "/data/adb/ap",  // also covers /data/adb/apatch
            "/data/adb/ksu",
            "/data/adb/zygisksu",
            "/data/adb/kernelpatch",
            "lsposed",
            "riru",
    };
    for (const char *token : kModuleTokens) {
        if (line.find(token) != std::string::npos) return true;
    }

    return false;
}

std::string read_self_mountinfo() {
    int fd = ::open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        LOGD("open mountinfo failed: %s", std::strerror(errno));
        return {};
    }
    std::string text;
    char buf[4096];
    ssize_t n;
    while ((n = ::read(fd, buf, sizeof(buf))) > 0) text.append(buf, static_cast<size_t>(n));
    ::close(fd);
    return text;
}

bool has_module_mounts() {
    for (const auto &line : split_lines(read_self_mountinfo())) {
        std::string mountpoint;
        if (is_module_mount(line, mountpoint)) return true;
    }
    return false;
}

void detach_module_mounts() {
    for (const auto &line : split_lines(read_self_mountinfo())) {
        std::string mountpoint;
        if (!is_module_mount(line, mountpoint)) continue;
        if (::umount2(mountpoint.c_str(), MNT_DETACH) == 0) {
            LOGD("detached %s", mountpoint.c_str());
        } else {
            LOGD("umount2(%s) failed: %s", mountpoint.c_str(), std::strerror(errno));
        }
    }
}

// Runs in the root companion. It never changes the companion's own namespace:
// a short-lived child waits for the app's private namespace, enters it with
// setns(), detaches the module mounts, and exits.
void companion_handler(int client) {
    ::signal(SIGCHLD, SIG_IGN);

    Config cfg = load_config();
    g_log = cfg.log;

    Request req{};

    size_t got = 0;
    while (got < sizeof(req)) {
        ssize_t n = ::read(client, reinterpret_cast<char *>(&req) + got, sizeof(req) - got);
        if (n <= 0) break;
        got += static_cast<size_t>(n);
    }
    if (got != sizeof(req) || req.magic != kRequestMagic || req.pid <= 1) {
        LOGD("invalid companion request got=%zu", got);
        ::close(client);
        return;
    }
    // The live config is authoritative here. This makes target/skip changes
    // effective immediately, including additional users and profiles.
    if (!cfg.hide_module_mounts || !should_hide(cfg, req.process)) {
        LOGD("skip %s: live config does not target it", req.process);
        send_ack(client);
        return;
    }

    pid_t child = ::fork();
    if (child != 0) {
        // Parent companion stays in its own namespace, the child keeps the
        // socket so it can acknowledge completion. On fork failure, ack
        // anyway so the app does not hang on a probe that will never finish.
        if (child < 0) {
            send_ack(client);
        } else {
            ::close(client);
        }
        return;
    }

    // Never unmount in a namespace shared with init, the companion, or zygote.
    // If specialization has not moved the app into its own namespace yet, wait
    // briefly, if it never does, skip instead of risking a global unmount.
    std::vector<std::string> shared = shared_mnt_namespaces();
    std::string current = read_mnt_ns(static_cast<int>(req.pid));
    if (current.empty()) {
        LOGD("pid=%d disappeared before namespace check", static_cast<int>(req.pid));
        ack_and_exit(client);
    }
    LOGD("pid=%d initial_ns=%s current_ns=%s", static_cast<int>(req.pid), req.mnt_ns,
         current.c_str());

    // preAppSpecialize runs inside the zygote mount namespace. If that is what
    // the request reported, wait until the process has moved into a different,
    // private namespace before unmounting anything there.
    const bool initial_shared = is_shared_namespace(req.mnt_ns, shared);
    if (is_shared_namespace(current, shared) ||
        (initial_shared && current == req.mnt_ns)) {
        LOGD("waiting for private mnt namespace of pid=%d (initial=%s current=%s)",
             static_cast<int>(req.pid), req.mnt_ns, current.c_str());
        bool private_ns = false;
        for (int i = 0; i < 1000; ++i) {  // 1000 * 5 ms = 5 s
            ::usleep(5000);
            current = read_mnt_ns(static_cast<int>(req.pid));
            if (current.empty()) ack_and_exit(client);
            if (!is_shared_namespace(current, shared) &&
                (!initial_shared || current != req.mnt_ns)) {
                private_ns = true;
                break;
            }
        }
        if (!private_ns) {
            LOGD("mnt namespace still shared for pid=%d; skip to avoid global unmount",
                 static_cast<int>(req.pid));
            ack_and_exit(client);
        }
    }
    LOGD("using private mnt namespace %s for pid=%d", current.c_str(),
         static_cast<int>(req.pid));

    char path[64];
    std::snprintf(path, sizeof(path), "/proc/%d/ns/mnt", static_cast<int>(req.pid));
    int nsfd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (nsfd < 0) {
        LOGD("open %s failed: %s", path, std::strerror(errno));
        ack_and_exit(client);
    }
    if (::setns(nsfd, CLONE_NEWNS) != 0) {
        LOGD("setns(%s) failed: %s", path, std::strerror(errno));
        ::close(nsfd);
        ack_and_exit(client);
    }
    ::close(nsfd);
    LOGD("entered mount namespace of pid=%d", static_cast<int>(req.pid));
    detach_module_mounts();
    if (has_module_mounts()) {
        LOGD("module mounts still present for %s; retrying once", req.process);
        ::usleep(50000);
        detach_module_mounts();
    }
    ack_and_exit(client);
}

class MountUnveilModule : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api *api, JNIEnv *env) override {
        api_ = api;
        env_ = env;
    }

    void preAppSpecialize(zygisk::AppSpecializeArgs *args) override {
        Config cfg = load_config();
        g_log = cfg.log;

        std::string process;
        if (env_ != nullptr && args != nullptr && args->nice_name != nullptr) {
            const char *name = env_->GetStringUTFChars(args->nice_name, nullptr);
            if (name != nullptr) {
                process = name;
                env_->ReleaseStringUTFChars(args->nice_name, name);
            }
        }

        if (process.empty()) return;

        // Fallback decision from a readable config, or the compiled default if
        // the app cannot read /data/adb. The companion re-checks the live
        // config, so edits take effect immediately, including other users.
        // Every non-skipped process sends a short probe, only processes that
        // look like targets here wait for the acknowledgement.
        const bool wait_for_ack = should_hide(cfg, process);
        if (cfg.hide_module_mounts && !in_list(process, cfg.skip)) {
            int fd = api_ != nullptr ? api_->connectCompanion() : -1;
            if (fd >= 0) {
                // A companion that closes early must not kill this app process
                // with SIGPIPE while the request is being written.
                ::signal(SIGPIPE, SIG_IGN);
                Request req{};
                req.magic = kRequestMagic;
                req.pid = static_cast<int32_t>(::getpid());
                std::string ns = read_mnt_ns(static_cast<int>(req.pid));
                std::snprintf(req.mnt_ns, sizeof(req.mnt_ns), "%s", ns.c_str());
                std::snprintf(req.process, sizeof(req.process), "%s", process.c_str());
                size_t written = 0;
                while (written < sizeof(req)) {
                    ssize_t n = ::write(fd, reinterpret_cast<const char *>(&req) + written,
                                        sizeof(req) - written);
                    if (n <= 0) break;
                    written += static_cast<size_t>(n);
                }
                bool acked = false;
                if (wait_for_ack) {
                    // Keeps Duck Detector's own startup checks from racing the
                    // cleanup. Non-target probes do not wait at all.
                    // The companion may wait up to 5 s for the private mount
                    // namespace plus a 50 ms retry, so wait at least that long
                    // before giving up on the acknowledgement.
                    struct pollfd pfd{fd, POLLIN, 0};
                    int ready = ::poll(&pfd, 1, 6000);
                    if (ready > 0) {
                        char ack = 0;
                        ssize_t n = ::read(fd, &ack, 1);
                        acked = (n == 1 && ack == 'A');
                    }
                }
                ::close(fd);
                LOGD("companion probe for %s pid=%d ns=%s wait=%d ack=%d", process.c_str(),
                     static_cast<int>(req.pid), req.mnt_ns, wait_for_ack ? 1 : 0,
                     acked ? 1 : 0);
            } else {
                LOGD("connectCompanion failed for %s", process.c_str());
            }
        }

        // Keep the denylist unmount narrow: only for processes that look like
        // targets from the app-side fallback config, and only while the module
        // mount cleanup is enabled at all (hide_module_mounts=0 disables both
        // the companion cleanup and this forced denylist unmount).
        if (cfg.hide_module_mounts && wait_for_ack && api_ != nullptr) {
            api_->setOption(zygisk::FORCE_DENYLIST_UNMOUNT);
            LOGD("FORCE_DENYLIST_UNMOUNT for %s", process.c_str());
        }
        // No callback runs after postSpecialize, so unloading here is safe.
        if (api_ != nullptr) api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
        LOGD("DLCLOSE set for %s", process.c_str());
    }

private:
    zygisk::Api *api_ = nullptr;
    JNIEnv *env_ = nullptr;
};

}  // namespace

REGISTER_ZYGISK_COMPANION(companion_handler)
REGISTER_ZYGISK_MODULE(MountUnveilModule)
