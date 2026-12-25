/* system_mgmt.c - power, network and printer management RPC for ok-de backendd.
 * Included by backendd/main.c after the shared helpers are defined.
 */
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <sys/stat.h>
#include <dirent.h>

/* ------------------------------------------------------------------ */
/* small helpers                                                      */
/* ------------------------------------------------------------------ */

static char *sm_trim_inplace(char *s)
{
    if (!s) return s;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' ||
                     s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
    return s;
}

static int sm_read_text(const char *path, char *buf, size_t bufsz)
{
    if (!buf || bufsz == 0) return 0;
    buf[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    if (!fgets(buf, (int)bufsz, f)) { fclose(f); buf[0] = 0; return 0; }
    fclose(f);
    size_t n = strlen(buf);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' ||
                     buf[n - 1] == ' ' || buf[n - 1] == '\t')) buf[--n] = 0;
    return n > 0;
}

static int sm_write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    int ok = fputs(text, f) >= 0 ? 0 : -1;
    if (fclose(f) != 0) ok = -1;
    return ok;
}

static long long sm_read_ll(const char *path, long long fallback)
{
    char buf[64];
    if (!sm_read_text(path, buf, sizeof(buf))) return fallback;
    char *end = NULL;
    long long v = strtoll(buf, &end, 10);
    if (end == buf) return fallback;
    return v;
}

static int sm_has_control(const char *s)
{
    if (!s) return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if (*p < 0x20 || *p == 0x7f) return 1;
    return 0;
}

static char *sm_find_program(const char *name)
{
    if (!name || !*name) return NULL;
    if (strchr(name, '/')) {
        if (access(name, X_OK) == 0) return g_strdup(name);
        return NULL;
    }
    const char *env = getenv("PATH");
    const char *defaults = "/usr/sbin:/usr/bin:/sbin:/bin:/usr/local/sbin:/usr/local/bin";
    size_t elen = env ? strlen(env) : 0;
    size_t dlen = strlen(defaults);
    char *all = g_malloc(elen + dlen + 2);
    if (env && elen) {
        memcpy(all, env, elen);
        all[elen] = ':';
        memcpy(all + elen + 1, defaults, dlen + 1);
    } else {
        memcpy(all, defaults, dlen + 1);
    }
    char *save = NULL;
    char *dir = strtok_r(all, ":", &save);
    char *found = NULL;
    while (dir) {
        if (*dir) {
            char cand[PATH_MAX];
            snprintf(cand, sizeof(cand), "%s/%s", dir, name);
            if (access(cand, X_OK) == 0) { found = g_strdup(cand); break; }
        }
        dir = strtok_r(NULL, ":", &save);
    }
    g_free(all);
    return found;
}

/* Run argv[0] with argv; capture combined stdout+stderr (bounded), 12s alarm. */
static int sm_run_capture(char *const argv[], char **out, int *exit_code)
{
    if (out) *out = NULL;
    if (exit_code) *exit_code = -1;
    if (!argv || !argv[0]) return -1;
    char *prog = sm_find_program(argv[0]);
    if (!prog) {
        if (out) *out = g_strdup("");
        return -1;
    }
    int pfd[2];
    if (pipe(pfd) != 0) { g_free(prog); return -1; }
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]); close(pfd[1]); g_free(prog); return -1;
    }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[1]);
        alarm(12);
        char *args[64];
        int i = 0;
        args[i++] = prog;
        for (int j = 1; argv[j] && i < 63; j++) args[i++] = argv[j];
        args[i] = NULL;
        execv(prog, args);
        _exit(127);
    }
    close(pfd[1]);
    GString *buf = g_string_new(NULL);
    char tmp[2048];
    ssize_t n;
    while ((n = read(pfd[0], tmp, sizeof(tmp) - 1)) > 0) {
        if (buf->len < 256 * 1024) {
            tmp[n] = 0;
            g_string_append(buf, tmp);
        }
    }
    close(pfd[0]);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    g_free(prog);
    if (out) *out = g_string_free(buf, FALSE);
    else g_string_free(buf, TRUE);
    if (exit_code) {
        if (WIFEXITED(st)) *exit_code = WEXITSTATUS(st);
        else if (WIFSIGNALED(st)) *exit_code = 128 + WTERMSIG(st);
        else *exit_code = -1;
    }
    return 0;
}

static int sm_spawn_detached_arg(char *const argv[])
{
    if (!argv || !argv[0]) return -1;
    char *prog = sm_find_program(argv[0]);
    if (!prog) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        /* redirect stdio to /dev/null so backendd pipes are not held */
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) {
            dup2(dn, STDIN_FILENO);
            dup2(dn, STDOUT_FILENO);
            dup2(dn, STDERR_FILENO);
            if (dn > 2) close(dn);
        }
        char *args[16];
        int i = 0;
        args[i++] = prog;
        for (int j = 1; argv[j] && i < 15; j++) args[i++] = argv[j];
        args[i] = NULL;
        execv(prog, args);
        _exit(127);
    }
    g_free(prog);
    if (pid < 0) return -1;
    return 0;
}

static int sm_run_status(char *const argv[], char **out, int *exit_code)
{
    int rc = sm_run_capture(argv, out, exit_code);
    if (rc != 0) {
        if (exit_code) *exit_code = 127;
        if (out && !*out) *out = g_strdup("");
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Power                                                              */
/* ------------------------------------------------------------------ */

static json_object *sm_power_brightness_obj(void)
{
    DIR *d = opendir("/sys/class/backlight");
    if (!d) return NULL;
    json_object *res = NULL;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        char p1[PATH_MAX], p2[PATH_MAX], b[64];
        snprintf(p1, sizeof(p1), "/sys/class/backlight/%s/max_brightness", de->d_name);
        snprintf(p2, sizeof(p2), "/sys/class/backlight/%s/brightness", de->d_name);
        long long max = sm_read_ll(p1, 0);
        long long cur = sm_read_ll(p2, -1);
        if (max <= 0 || cur < 0) continue;
        if (cur > max) cur = max;
        int pct = (int)((cur * 100 + max / 2) / max);
        res = json_object_new_object();
        json_object_object_add(res, "device", json_object_new_string(de->d_name));
        json_object_object_add(res, "value", json_object_new_int((int)cur));
        json_object_object_add(res, "max", json_object_new_int((int)max));
        json_object_object_add(res, "percent", json_object_new_int(pct));
        break;
    }
    closedir(d);
    return res;
}

static json_object *sm_power_status(void)
{
    json_object *res = json_object_new_object();
    char host[256] = "";
    if (gethostname(host, sizeof(host) - 1) != 0) host[0] = 0;
    host[sizeof(host) - 1] = 0;
    json_object_object_add(res, "hostname", json_object_new_string(host));

    json_object *batts = json_object_new_array();
    int ac_known = 0, ac_online = 0;
    DIR *d = opendir("/sys/class/power_supply");
    if (d) {
        struct dirent *de;
        char names[64][64];
        int nnames = 0;
        while ((de = readdir(d)) && nnames < 64) {
            if (de->d_name[0] == '.') continue;
            snprintf(names[nnames], sizeof(names[nnames]), "%s", de->d_name);
            nnames++;
        }
        closedir(d);
        for (int i = 0; i < nnames; i++) {
            char p[PATH_MAX], type[64] = "";
            snprintf(p, sizeof(p), "/sys/class/power_supply/%s/type", names[i]);
            sm_read_text(p, type, sizeof(type));
            if (strcasecmp(type, "Battery") == 0) {
                int pct = -1;
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/capacity", names[i]);
                long long cap = sm_read_ll(p, -1);
                if (cap >= 0) pct = (int)cap;
                else {
                    snprintf(p, sizeof(p), "/sys/class/power_supply/%s/energy_now", names[i]);
                    long long now = sm_read_ll(p, -1);
                    snprintf(p, sizeof(p), "/sys/class/power_supply/%s/energy_full", names[i]);
                    long long full = sm_read_ll(p, -1);
                    if (now >= 0 && full > 0) pct = (int)((now * 100 + full / 2) / full);
                    else {
                        snprintf(p, sizeof(p), "/sys/class/power_supply/%s/charge_now", names[i]);
                        now = sm_read_ll(p, -1);
                        snprintf(p, sizeof(p), "/sys/class/power_supply/%s/charge_full", names[i]);
                        full = sm_read_ll(p, -1);
                        if (now >= 0 && full > 0) pct = (int)((now * 100 + full / 2) / full);
                    }
                }
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                char status[64] = "Unknown";
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/status", names[i]);
                sm_read_text(p, status, sizeof(status));
                char present[16] = "1";
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/present", names[i]);
                sm_read_text(p, present, sizeof(present));
                json_object *b = json_object_new_object();
                json_object_object_add(b, "name", json_object_new_string(names[i]));
                json_object_object_add(b, "status", json_object_new_string(status));
                json_object_object_add(b, "capacity", json_object_new_int(pct));
                json_object_object_add(b, "present",
                    json_object_new_boolean(strcmp(present, "0") != 0));
                json_object_array_add(batts, b);
            } else if (strcasecmp(type, "Mains") == 0 || strcasecmp(type, "USB") == 0 ||
                       strcasecmp(type, "AC") == 0) {
                char on[16] = "";
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/online", names[i]);
                if (sm_read_text(p, on, sizeof(on))) {
                    ac_known = 1;
                    if (strcmp(on, "1") == 0) ac_online = 1;
                }
            }
        }
    }
    json_object_object_add(res, "batteries", batts);
    json_object_object_add(res, "acKnown", json_object_new_boolean(ac_known));
    json_object_object_add(res, "acOnline", json_object_new_boolean(ac_online));

    char gov[64] = "";
    sm_read_text("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", gov, sizeof(gov));
    json_object *govs = json_object_new_array();
    char avail[512] = "";
    if (sm_read_text("/sys/devices/system/cpu/cpu0/cpufreq/scaling_available_governors",
                     avail, sizeof(avail))) {
        char *save = NULL;
        for (char *t = strtok_r(avail, " \t", &save); t; t = strtok_r(NULL, " \t", &save))
            json_object_array_add(govs, json_object_new_string(t));
    }
    json_object_object_add(res, "governor", json_object_new_string(gov));
    json_object_object_add(res, "governors", govs);

    json_object *br = sm_power_brightness_obj();
    if (br) json_object_object_add(res, "brightness", br);

    char ubuf[64] = "";
    sm_read_text("/proc/uptime", ubuf, sizeof(ubuf));
    double up_d = 0;
    sscanf(ubuf, "%lf", &up_d);
    json_object_object_add(res, "uptime", json_object_new_int((int)up_d));

    char load[128] = "";
    sm_read_text("/proc/loadavg", load, sizeof(load));
    json_object_object_add(res, "loadavg", json_object_new_string(load));

    return res;
}

static json_object *sm_power_set_brightness(json_object *params, char **ec, char **em)
{
    DIR *d = opendir("/sys/class/backlight");
    char dev[128] = "";
    long long max = 0;
    if (d) {
        struct dirent *de;
        while ((de = readdir(d))) {
            if (de->d_name[0] == '.') continue;
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "/sys/class/backlight/%s/max_brightness", de->d_name);
            long long m = sm_read_ll(p, 0);
            if (m > 0) {
                snprintf(dev, sizeof(dev), "%s", de->d_name);
                max = m;
                break;
            }
        }
        closedir(d);
    }
    if (!dev[0] || max <= 0) {
        set_error(ec, em, "NOT_SUPPORTED", "未检测到背光设备");
        return NULL;
    }
    json_object *v = NULL;
    long long val = -1;
    if (params && json_object_object_get_ex(params, "value", &v) && v) {
        val = json_object_get_int64(v);
    } else if (params && json_object_object_get_ex(params, "percent", &v) && v) {
        int pct = json_object_get_int(v);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        val = (max * pct + 50) / 100;
    } else {
        set_error(ec, em, "INVALID_PARAMS", "需要 value 或 percent");
        return NULL;
    }
    if (val < 0) val = 0;
    if (val > max) val = max;
    char path[PATH_MAX], text[32];
    snprintf(path, sizeof(path), "/sys/class/backlight/%s/brightness", dev);
    snprintf(text, sizeof(text), "%lld", val);
    if (sm_write_text(path, text) != 0) {
        set_error(ec, em, "POWER_IO", "写入背光失败（需要 root 权限）");
        return NULL;
    }
    json_object *b = sm_power_brightness_obj();
    if (!b) b = json_object_new_object();
    return b;
}

static json_object *sm_power_set_governor(json_object *params, char **ec, char **em)
{
    const char *gov = param_str(params, "governor");
    if (!gov || !*gov || sm_has_control(gov)) {
        set_error(ec, em, "INVALID_PARAMS", "governor 无效");
        return NULL;
    }
    char avail[512] = "";
    if (!sm_read_text("/sys/devices/system/cpu/cpu0/cpufreq/scaling_available_governors",
                      avail, sizeof(avail))) {
        set_error(ec, em, "NOT_SUPPORTED", "系统未提供 CPU 调频接口");
        return NULL;
    }
    gboolean ok = FALSE;
    char *save = NULL;
    for (char *t = strtok_r(avail, " \t", &save); t; t = strtok_r(NULL, " \t", &save))
        if (strcmp(t, gov) == 0) { ok = TRUE; break; }
    if (!ok) {
        set_error(ec, em, "INVALID_PARAMS", "不支持的 CPU 调频策略");
        return NULL;
    }
    int written = 0;
    DIR *d = opendir("/sys/devices/system/cpu");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d))) {
            if (strncmp(de->d_name, "cpu", 3) != 0 || de->d_name[3] < '0' || de->d_name[3] > '9')
                continue;
            char path[PATH_MAX];
            snprintf(path, sizeof(path), "/sys/devices/system/cpu/%s/cpufreq/scaling_governor",
                     de->d_name);
            if (access(path, W_OK) == 0 && sm_write_text(path, gov) == 0) written++;
        }
        closedir(d);
    }
    if (written == 0) {
        set_error(ec, em, "POWER_IO", "写入 CPU 调频策略失败（需要 root 权限）");
        return NULL;
    }
    json_object *res = json_object_new_object();
    json_object_object_add(res, "governor", json_object_new_string(gov));
    json_object_object_add(res, "cpus", json_object_new_int(written));
    return res;
}

static json_object *sm_power_action(const char *action, char **ec, char **em)
{
    int ok = 0;
    if (strcmp(action, "lock") == 0) {
        if (sm_spawn_detached_arg((char *const[]){ "loginctl", "lock-session", NULL }) == 0) ok = 1;
        else if (sm_spawn_detached_arg((char *const[]){ "xset", "s", "activate", NULL }) == 0) ok = 1;
    } else if (strcmp(action, "suspend") == 0) {
        if (sm_spawn_detached_arg((char *const[]){ "loginctl", "suspend", NULL }) == 0) ok = 1;
        else if (sm_spawn_detached_arg((char *const[]){ "/bin/sh", "-c",
                                                       "echo mem > /sys/power/state", NULL }) == 0) ok = 1;
    } else if (strcmp(action, "reboot") == 0) {
        if (sm_spawn_detached_arg((char *const[]){ "systemctl", "reboot", NULL }) == 0) ok = 1;
        else if (sm_spawn_detached_arg((char *const[]){ "/sbin/reboot", NULL }) == 0) ok = 1;
        else if (sm_spawn_detached_arg((char *const[]){ "/bin/sh", "-c", "reboot", NULL }) == 0) ok = 1;
    } else if (strcmp(action, "shutdown") == 0) {
        if (sm_spawn_detached_arg((char *const[]){ "systemctl", "poweroff", NULL }) == 0) ok = 1;
        else if (sm_spawn_detached_arg((char *const[]){ "/sbin/poweroff", NULL }) == 0) ok = 1;
        else if (sm_spawn_detached_arg((char *const[]){ "/bin/sh", "-c", "poweroff", NULL }) == 0) ok = 1;
    }
    if (!ok) {
        set_error(ec, em, "NOT_SUPPORTED", "找不到可用的电源管理命令");
        return NULL;
    }
    json_object *res = json_object_new_object();
    json_object_object_add(res, "action", json_object_new_string(action));
    json_object_object_add(res, "accepted", json_object_new_boolean(1));
    return res;
}

/* ------------------------------------------------------------------ */
/* Network                                                            */
/* ------------------------------------------------------------------ */

/* Terse nmcli field splitter: colon separates, backslash escapes next char. */
static int sm_split_terse(char *line, char **fields, int max_fields)
{
    int n = 0;
    char *start = line;
    char *out = line;
    if (max_fields <= 0) return 0;
    fields[n++] = line;
    for (char *p = line; *p; p++) {
        if (*p == '\\' && p[1]) {
            p++;
            *out++ = *p;
        } else if (*p == ':') {
            *out++ = 0;
            start = out;
            if (n < max_fields) fields[n++] = start;
            else { n++; }
        } else {
            *out++ = *p;
        }
    }
    *out = 0;
    return n;
}

static int sm_has_nmcli(void)
{
    static int cached = -1;
    if (cached >= 0) return cached;
    char *p = sm_find_program("nmcli");
    cached = p != NULL;
    g_free(p);
    return cached;
}

static int sm_iface_prefix4(struct sockaddr_in *sin)
{
    if (!sin) return 0;
    uint32_t m = ntohl(sin->sin_addr.s_addr);
    int bits = 0;
    while (m) { bits += m & 1; m >>= 1; }
    return bits;
}

static int sm_iface_prefix6(struct sockaddr_in6 *sin6)
{
    if (!sin6) return 0;
    int bits = 0;
    for (int i = 0; i < 16; i++) {
        unsigned char b = sin6->sin6_addr.s6_addr[i];
        while (b) { bits += b & 1; b >>= 1; }
    }
    return bits;
}

static json_object *sm_find_via_name(json_object *arr, const char *key, const char *name)
{
    size_t n = json_object_array_length(arr);
    for (size_t i = 0; i < n; i++) {
        json_object *o = json_object_array_get_idx(arr, i);
        json_object *v = NULL;
        if (o && json_object_object_get_ex(o, key, &v) && v) {
            const char *s = json_object_get_string(v);
            if (s && strcmp(s, name) == 0) return o;
        }
    }
    return NULL;
}

static json_object *sm_network_status(void)
{
    json_object *res = json_object_new_object();
    json_object *ifaces = json_object_new_array();

    struct ifaddrs *ifas = NULL;
    if (getifaddrs(&ifas) != 0) ifas = NULL;

    DIR *d = opendir("/sys/class/net");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d))) {
            if (de->d_name[0] == '.') continue;
            const char *name = de->d_name;
            json_object *o = json_object_new_object();
            json_object_object_add(o, "name", json_object_new_string(name));
            json_object_object_add(o, "loopback", json_object_new_boolean(strcmp(name, "lo") == 0));
            char path[PATH_MAX], buf[256] = "";
            snprintf(path, sizeof(path), "/sys/class/net/%s/operstate", name);
            sm_read_text(path, buf, sizeof(buf));
            json_object_object_add(o, "operstate", json_object_new_string(*buf ? buf : "unknown"));
            snprintf(path, sizeof(path), "/sys/class/net/%s/address", name);
            buf[0] = 0;
            sm_read_text(path, buf, sizeof(buf));
            json_object_object_add(o, "mac", json_object_new_string(buf));
            snprintf(path, sizeof(path), "/sys/class/net/%s/wireless", name);
            json_object_object_add(o, "wireless",
                json_object_new_boolean(access(path, F_OK) == 0));
            int up = 0, running = 0;
            unsigned int flags = 0;
            if (ifas) {
                for (struct ifaddrs *ifa = ifas; ifa; ifa = ifa->ifa_next) {
                    if (ifa->ifa_name && strcmp(ifa->ifa_name, name) == 0) {
                        flags = ifa->ifa_flags;
                        up = (flags & IFF_UP) != 0;
                        running = (flags & IFF_RUNNING) != 0;
                        break;
                    }
                }
            }
            json_object_object_add(o, "up", json_object_new_boolean(up));
            json_object_object_add(o, "running", json_object_new_boolean(running));
            json_object *v4 = json_object_new_array();
            json_object *v6 = json_object_new_array();
            char first4[INET_ADDRSTRLEN] = "", first6[INET6_ADDRSTRLEN] = "";
            if (ifas) {
                for (struct ifaddrs *ifa = ifas; ifa; ifa = ifa->ifa_next) {
                    if (!ifa->ifa_name || strcmp(ifa->ifa_name, name) != 0 || !ifa->ifa_addr)
                        continue;
                    if (ifa->ifa_addr->sa_family == AF_INET) {
                        struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
                        char ip[INET_ADDRSTRLEN] = "";
                        if (inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip))) {
                            json_object *a = json_object_new_object();
                            json_object_object_add(a, "address", json_object_new_string(ip));
                            json_object_object_add(a, "prefix",
                                json_object_new_int(sm_iface_prefix4((struct sockaddr_in *)ifa->ifa_netmask)));
                            json_object_array_add(v4, a);
                            if (!first4[0]) snprintf(first4, sizeof(first4), "%s", ip);
                        }
                    } else if (ifa->ifa_addr->sa_family == AF_INET6) {
                        struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)ifa->ifa_addr;
                        char ip[INET6_ADDRSTRLEN] = "";
                        if (inet_ntop(AF_INET6, &sin6->sin6_addr, ip, sizeof(ip))) {
                            json_object *a = json_object_new_object();
                            json_object_object_add(a, "address", json_object_new_string(ip));
                            json_object_object_add(a, "prefix",
                                json_object_new_int(sm_iface_prefix6((struct sockaddr_in6 *)ifa->ifa_netmask)));
                            json_object_array_add(v6, a);
                            if (!first6[0] && strncmp(ip, "fe80:", 5) != 0)
                                snprintf(first6, sizeof(first6), "%s", ip);
                        }
                    }
                }
            }
            json_object_object_add(o, "ipv4", json_object_new_string(first4));
            json_object_object_add(o, "ipv6", json_object_new_string(first6));
            json_object_object_add(o, "ipv4List", v4);
            json_object_object_add(o, "ipv6List", v6);
            json_object_array_add(ifaces, o);
        }
        closedir(d);
    }
    if (ifas) freeifaddrs(ifas);

    int nm_ok = 0;
    if (sm_has_nmcli()) {
        char *out = NULL; int rc = -1;
        char *argv[] = { "nmcli", "-t", "-f", "DEVICE,TYPE,STATE,CONNECTION", "device", "status", NULL };
        if (sm_run_status(argv, &out, &rc) == 0 && rc == 0) {
            nm_ok = 1;
            char **lines = g_strsplit(out ? out : "", "\n", -1);
            for (int i = 0; lines && lines[i]; i++) {
                if (!lines[i][0]) continue;
                char *f[4] = { NULL, NULL, NULL, NULL };
                int n = sm_split_terse(lines[i], f, 4);
                if (n < 4 || !f[0]) continue;
                json_object *io = sm_find_via_name(ifaces, "name", f[0]);
                if (!io) continue;
                json_object_object_add(io, "type", json_object_new_string(f[1] ? f[1] : ""));
                json_object_object_add(io, "nmState", json_object_new_string(f[2] ? f[2] : ""));
                json_object_object_add(io, "connection", json_object_new_string(f[3] ? f[3] : ""));
            }
            g_strfreev(lines);
        }
        g_free(out);
    }
    json_object_object_add(res, "manager", json_object_new_string(nm_ok ? "NetworkManager" : "sysfs"));
    json_object_object_add(res, "interfaces", ifaces);
    return res;
}

static json_object *sm_network_connections(void)
{
    json_object *res = json_object_new_object();
    json_object *arr = json_object_new_array();
    json_object_object_add(res, "connections", arr);
    if (!sm_has_nmcli()) {
        json_object_object_add(res, "manager", json_object_new_string("none"));
        return res;
    }
    char *out = NULL; int rc = -1;
    char *argv[] = { "nmcli", "-t", "-f", "NAME,UUID,TYPE,DEVICE,ACTIVE", "connection", "show", NULL };
    if (sm_run_status(argv, &out, &rc) != 0 || rc != 0) {
        json_object_object_add(res, "manager", json_object_new_string("none"));
        g_free(out);
        return res;
    }
    json_object_object_add(res, "manager", json_object_new_string("NetworkManager"));
    char **lines = g_strsplit(out ? out : "", "\n", -1);
    for (int i = 0; lines && lines[i]; i++) {
        if (!lines[i][0]) continue;
        char *f[5] = { NULL, NULL, NULL, NULL, NULL };
        int n = sm_split_terse(lines[i], f, 5);
        if (n < 4 || !f[0]) continue;
        json_object *o = json_object_new_object();
        json_object_object_add(o, "name", json_object_new_string(f[0]));
        json_object_object_add(o, "uuid", json_object_new_string(n > 1 && f[1] ? f[1] : ""));
        json_object_object_add(o, "type", json_object_new_string(n > 2 && f[2] ? f[2] : ""));
        json_object_object_add(o, "device", json_object_new_string(n > 3 && f[3] ? f[3] : ""));
        gboolean active = n > 4 && f[4] && strcmp(f[4], "yes") == 0;
        json_object_object_add(o, "active", json_object_new_boolean(active));
        json_object_array_add(arr, o);
    }
    g_strfreev(lines);
    g_free(out);
    return res;
}

static json_object *sm_network_wifi_scan(json_object *params, char **ec, char **em)
{
    const char *dev = param_str(params, "device");
    if (!dev || !*dev || sm_has_control(dev)) {
        set_error(ec, em, "INVALID_PARAMS", "需要指定无线网卡 device");
        return NULL;
    }
    if (!sm_has_nmcli()) {
        set_error(ec, em, "UNSUPPORTED", "未安装 NetworkManager (nmcli)");
        return NULL;
    }
    char *out = NULL; int rc = -1;
    char *argv[] = { "nmcli", "-t", "-f", "SSID,SIGNAL,SECURITY", "device", "wifi", "list",
                     "ifname", (char *)dev, "--rescan", "yes", NULL };
    if (sm_run_status(argv, &out, &rc) != 0 || rc != 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "扫描无线网络失败：%s",
                 out ? sm_trim_inplace(out) : "nmcli 执行失败");
        set_error(ec, em, "WIFI_SCAN_FAILED", msg);
        g_free(out);
        return NULL;
    }
    struct wifi_entry { char ssid[256]; int signal; char security[128]; };
    struct wifi_entry *items = g_new0(struct wifi_entry, 128);
    int count = 0;
    char **lines = g_strsplit(out ? out : "", "\n", -1);
    for (int i = 0; lines && lines[i]; i++) {
        if (!lines[i][0]) continue;
        char *f[3] = { NULL, NULL, NULL };
        int n = sm_split_terse(lines[i], f, 3);
        if (n < 2 || !f[0] || !f[0][0]) continue;
        const char *ssid = f[0];
        int sig = atoi(f[1] ? f[1] : "0");
        const char *sec = (n > 2 && f[2] && strcmp(f[2], "--") != 0) ? f[2] : "";
        int found = -1;
        for (int k = 0; k < count; k++)
            if (strcmp(items[k].ssid, ssid) == 0) { found = k; break; }
        if (found < 0 && count < 128) {
            found = count++;
            snprintf(items[found].ssid, sizeof(items[found].ssid), "%s", ssid);
            snprintf(items[found].security, sizeof(items[found].security), "%s", sec);
            items[found].signal = sig;
        } else if (found >= 0 && sig > items[found].signal) {
            items[found].signal = sig;
            snprintf(items[found].security, sizeof(items[found].security), "%s", sec);
        }
    }
    g_strfreev(lines);
    g_free(out);
    for (int i = 1; i < count; i++) {
        struct wifi_entry key = items[i];
        int j = i - 1;
        while (j >= 0 && items[j].signal < key.signal) { items[j + 1] = items[j]; j--; }
        items[j + 1] = key;
    }
    json_object *res = json_object_new_object();
    json_object *arr = json_object_new_array();
    for (int i = 0; i < count; i++) {
        json_object *o = json_object_new_object();
        json_object_object_add(o, "ssid", json_object_new_string(items[i].ssid));
        json_object_object_add(o, "signal", json_object_new_int(items[i].signal));
        json_object_object_add(o, "security", json_object_new_string(items[i].security));
        json_object_array_add(arr, o);
    }
    g_free(items);
    json_object_object_add(res, "networks", arr);
    json_object_object_add(res, "device", json_object_new_string(dev));
    return res;
}

static json_object *sm_network_connect(json_object *params, char **ec, char **em)
{
    if (!sm_has_nmcli()) {
        set_error(ec, em, "UNSUPPORTED", "未安装 NetworkManager (nmcli)");
        return NULL;
    }
    const char *connection = param_str(params, "connection");
    const char *ssid = param_str(params, "ssid");
    const char *password = param_str(params, "password");
    const char *device = param_str(params, "device");
    json_object *hidden_v = NULL;
    gboolean hidden = FALSE;
    if (params && json_object_object_get_ex(params, "hidden", &hidden_v) && hidden_v)
        hidden = json_object_get_boolean(hidden_v);
    if ((connection && sm_has_control(connection)) || (ssid && sm_has_control(ssid)) ||
        (password && sm_has_control(password)) || (device && sm_has_control(device))) {
        set_error(ec, em, "INVALID_PARAMS", "参数包含控制字符");
        return NULL;
    }
    char *out = NULL; int rc = -1;
    if (connection && *connection) {
        char *argv[] = { "nmcli", "connection", "up", (char *)connection, NULL };
        sm_run_status(argv, &out, &rc);
    } else if (ssid && *ssid) {
        char *argv[16]; int i = 0;
        argv[i++] = "nmcli"; argv[i++] = "device"; argv[i++] = "wifi";
        argv[i++] = "connect"; argv[i++] = (char *)ssid;
        if (password && *password) { argv[i++] = "password"; argv[i++] = (char *)password; }
        if (device && *device) { argv[i++] = "ifname"; argv[i++] = (char *)device; }
        if (hidden) { argv[i++] = "hidden"; argv[i++] = "yes"; }
        argv[i] = NULL;
        sm_run_status(argv, &out, &rc);
    } else {
        set_error(ec, em, "INVALID_PARAMS", "需要 connection 或 ssid");
        return NULL;
    }
    if (rc != 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "连接失败：%s",
                 out && *out ? sm_trim_inplace(out) : "nmcli 执行失败");
        set_error(ec, em, "NETWORK_CONNECT_FAILED", msg);
        g_free(out);
        return NULL;
    }
    json_object *res = json_object_new_object();
    json_object_object_add(res, "connected", json_object_new_boolean(1));
    json_object_object_add(res, "output", json_object_new_string(out ? sm_trim_inplace(out) : ""));
    g_free(out);
    return res;
}

static json_object *sm_network_disconnect(json_object *params, char **ec, char **em)
{
    if (!sm_has_nmcli()) {
        set_error(ec, em, "UNSUPPORTED", "未安装 NetworkManager (nmcli)");
        return NULL;
    }
    const char *connection = param_str(params, "connection");
    const char *device = param_str(params, "device");
    if ((connection && sm_has_control(connection)) || (device && sm_has_control(device))) {
        set_error(ec, em, "INVALID_PARAMS", "参数包含控制字符");
        return NULL;
    }
    char *out = NULL; int rc = -1;
    if (connection && *connection) {
        char *argv[] = { "nmcli", "connection", "down", (char *)connection, NULL };
        sm_run_status(argv, &out, &rc);
    } else if (device && *device) {
        char *argv[] = { "nmcli", "device", "disconnect", (char *)device, NULL };
        sm_run_status(argv, &out, &rc);
    } else {
        set_error(ec, em, "INVALID_PARAMS", "需要 connection 或 device");
        return NULL;
    }
    if (rc != 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "断开失败：%s",
                 out && *out ? sm_trim_inplace(out) : "nmcli 执行失败");
        set_error(ec, em, "NETWORK_DISCONNECT_FAILED", msg);
        g_free(out);
        return NULL;
    }
    g_free(out);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "disconnected", json_object_new_boolean(1));
    return res;
}

static json_object *sm_network_set_networking(json_object *params, char **ec, char **em)
{
    if (!sm_has_nmcli()) {
        set_error(ec, em, "UNSUPPORTED", "未安装 NetworkManager (nmcli)");
        return NULL;
    }
    gboolean enabled = param_bool(params, "enabled", TRUE);
    char *out = NULL; int rc = -1;
    char *argv[] = { "nmcli", "networking", enabled ? "on" : "off", NULL };
    sm_run_status(argv, &out, &rc);
    if (rc != 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "切换网络开关失败：%s",
                 out && *out ? sm_trim_inplace(out) : "nmcli 执行失败");
        set_error(ec, em, "NETWORK_TOGGLE_FAILED", msg);
        g_free(out);
        return NULL;
    }
    g_free(out);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "enabled", json_object_new_boolean(enabled));
    return res;
}

/* ------------------------------------------------------------------ */
/* Printer (CUPS)                                                     */
/* ------------------------------------------------------------------ */

static int sm_valid_printer_name(const char *name)
{
    if (!name || !*name) return 0;
    size_t n = strlen(name);
    if (n > 64) return 0;
    if (!(isalnum((unsigned char)name[0]))) return 0;
    for (size_t i = 1; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!(isalnum(c) || c == '_' || c == '-' || c == '.')) return 0;
    }
    return 1;
}

static int sm_valid_job_id(const char *id)
{
    if (!id || !*id || strlen(id) > 128) return 0;
    for (size_t i = 0; id[i]; i++) {
        unsigned char c = (unsigned char)id[i];
        if (!(isalnum(c) || c == '_' || c == '-' || c == '.')) return 0;
    }
    return 1;
}

static json_object *sm_printer_list(void)
{
    json_object *res = json_object_new_object();
    json_object *arr = json_object_new_array();
    json_object_object_add(res, "printers", arr);
    json_object_object_add(res, "default", json_object_new_string(""));
    char *lp = sm_find_program("lpstat");
    if (!lp) {
        json_object_object_add(res, "available", json_object_new_boolean(0));
        json_object_object_add(res, "message", json_object_new_string("未安装 CUPS（找不到 lpstat）"));
        return res;
    }
    g_free(lp);
    json_object_object_add(res, "available", json_object_new_boolean(1));
    char *out = NULL; int rc = -1;
    char *argv[] = { "lpstat", "-p", "-d", NULL };
    sm_run_status(argv, &out, &rc);
    char default_name[256] = "";
    if (out) {
        char **lines = g_strsplit(out, "\n", -1);
        for (int i = 0; lines && lines[i]; i++) {
            char *line = sm_trim_inplace(lines[i]);
            if (!*line) continue;
            if (g_str_has_prefix(line, "printer ")) {
                char *rest = line + 8;
                char *sp = rest;
                while (*sp && *sp != ' ' && *sp != '\t') sp++;
                char saved = *sp; *sp = 0;
                const char *name = rest;
                const char *tail = saved ? sp + 1 : "";
                const char *state = "unknown";
                if (strstr(tail, "disabled")) state = "disabled";
                else if (strstr(tail, "printing")) state = "printing";
                else if (strstr(tail, "idle")) state = "idle";
                json_object *o = json_object_new_object();
                json_object_object_add(o, "name", json_object_new_string(name));
                json_object_object_add(o, "state", json_object_new_string(state));
                json_object_object_add(o, "enabled",
                    json_object_new_boolean(strcmp(state, "disabled") != 0));
                json_object_object_add(o, "default", json_object_new_boolean(0));
                json_object_object_add(o, "uri", json_object_new_string(""));
                json_object_array_add(arr, o);
                *sp = saved;
            } else if (g_str_has_prefix(line, "system default destination:")) {
                char *v = line + strlen("system default destination:");
                v = sm_trim_inplace(v);
                snprintf(default_name, sizeof(default_name), "%s", v);
            }
        }
        g_strfreev(lines);
    }
    g_free(out);
    /* device URIs */
    out = NULL; rc = -1;
    char *vargv[] = { "lpstat", "-v", NULL };
    if (sm_run_status(vargv, &out, &rc) == 0 && out) {
        char **lines = g_strsplit(out, "\n", -1);
        for (int i = 0; lines && lines[i]; i++) {
            char *line = sm_trim_inplace(lines[i]);
            if (!g_str_has_prefix(line, "device for ")) continue;
            char *rest = line + strlen("device for ");
            char *colon = strchr(rest, ':');
            if (!colon) continue;
            *colon = 0;
            char *name = sm_trim_inplace(rest);
            char *uri = sm_trim_inplace(colon + 1);
            json_object *o = sm_find_via_name(arr, "name", name);
            if (!o) continue;
            json_object_object_add(o, "uri", json_object_new_string(uri));
        }
        g_strfreev(lines);
    }
    g_free(out);
    if (default_name[0]) {
        json_object_object_add(res, "default", json_object_new_string(default_name));
        size_t n = json_object_array_length(arr);
        for (size_t i = 0; i < n; i++) {
            json_object *o = json_object_array_get_idx(arr, i);
            json_object *nv = NULL;
            if (o && json_object_object_get_ex(o, "name", &nv) && nv &&
                strcmp(json_object_get_string(nv), default_name) == 0) {
                json_object_object_add(o, "default", json_object_new_boolean(1));
            }
        }
    }
    return res;
}

static json_object *sm_printer_add(json_object *params, char **ec, char **em)
{
    const char *name = param_str(params, "name");
    const char *uri = param_str(params, "uri");
    const char *model = param_str(params, "model");
    const char *location = param_str(params, "location");
    const char *info = param_str(params, "info");
    if (!sm_valid_printer_name(name)) {
        set_error(ec, em, "INVALID_PARAMS", "打印机名称只能包含字母、数字、下划线、点和中划线，且以字母数字开头");
        return NULL;
    }
    if (!uri || !*uri || strlen(uri) > 512 || sm_has_control(uri)) {
        set_error(ec, em, "INVALID_PARAMS", "打印机地址 uri 无效");
        return NULL;
    }
    if (sm_has_control(model) || sm_has_control(location) || sm_has_control(info)) {
        set_error(ec, em, "INVALID_PARAMS", "参数包含控制字符");
        return NULL;
    }
    if (!sm_find_program("lpadmin")) {
        set_error(ec, em, "UNSUPPORTED", "未安装 CUPS（找不到 lpadmin）");
        return NULL;
    }
    char *argv[16]; int i = 0;
    argv[i++] = "lpadmin"; argv[i++] = "-p"; argv[i++] = (char *)name;
    argv[i++] = "-E"; argv[i++] = "-v"; argv[i++] = (char *)uri;
    if (model && *model) { argv[i++] = "-m"; argv[i++] = (char *)model; }
    if (location && *location) { argv[i++] = "-L"; argv[i++] = (char *)location; }
    if (info && *info) { argv[i++] = "-D"; argv[i++] = (char *)info; }
    argv[i] = NULL;
    char *out = NULL; int rc = -1;
    sm_run_status(argv, &out, &rc);
    if (rc != 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "添加打印机失败：%s",
                 out && *out ? sm_trim_inplace(out) : "lpadmin 执行失败");
        set_error(ec, em, "PRINTER_ADD_FAILED", msg);
        g_free(out);
        return NULL;
    }
    g_free(out);
    gboolean make_default = param_bool(params, "makeDefault", FALSE);
    if (make_default) {
        char *dargv[] = { "lpadmin", "-d", (char *)name, NULL };
        char *dout = NULL; int drc = -1;
        sm_run_status(dargv, &dout, &drc);
        g_free(dout);
    }
    json_object *res = json_object_new_object();
    json_object_object_add(res, "name", json_object_new_string(name));
    return res;
}

static json_object *sm_printer_simple_cmd(const char *method, json_object *params,
                                          char **ec, char **em)
{
    const char *name = param_str(params, "name");
    if (!sm_valid_printer_name(name)) {
        set_error(ec, em, "INVALID_PARAMS", "打印机名称无效");
        return NULL;
    }
    char *argv[8]; int i = 0;
    const char *prog = NULL;
    if (strcmp(method, "printer.setDefault") == 0) {
        prog = "lpadmin";
        argv[i++] = "lpadmin"; argv[i++] = "-d"; argv[i++] = (char *)name;
    } else if (strcmp(method, "printer.pause") == 0) {
        prog = "cupsdisable";
        argv[i++] = "cupsdisable"; argv[i++] = (char *)name;
    } else if (strcmp(method, "printer.resume") == 0) {
        prog = "cupsenable";
        argv[i++] = "cupsenable"; argv[i++] = (char *)name;
    } else if (strcmp(method, "printer.remove") == 0) {
        prog = "lpadmin";
        argv[i++] = "lpadmin"; argv[i++] = "-x"; argv[i++] = (char *)name;
    } else {
        set_error(ec, em, "UNSUPPORTED", "未知打印机操作");
        return NULL;
    }
    argv[i] = NULL;
    if (!sm_find_program(prog)) {
        char msg[128]; snprintf(msg, sizeof(msg), "未安装 CUPS（找不到 %s）", prog);
        set_error(ec, em, "UNSUPPORTED", msg);
        return NULL;
    }
    char *out = NULL; int rc = -1;
    sm_run_status(argv, &out, &rc);
    if (rc != 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "操作失败：%s",
                 out && *out ? sm_trim_inplace(out) : "命令执行失败");
        set_error(ec, em, "PRINTER_OP_FAILED", msg);
        g_free(out);
        return NULL;
    }
    if (strcmp(method, "printer.resume") == 0) {
        char *aargv[] = { "cupsaccept", (char *)name, NULL };
        if (sm_find_program("cupsaccept")) {
            char *aout = NULL; int arc = -1;
            sm_run_status(aargv, &aout, &arc);
            g_free(aout);
        }
    }
    g_free(out);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "name", json_object_new_string(name));
    json_object_object_add(res, "ok", json_object_new_boolean(1));
    return res;
}

static json_object *sm_printer_test(json_object *params, char **ec, char **em)
{
    const char *name = param_str(params, "name");
    if (!sm_valid_printer_name(name)) {
        set_error(ec, em, "INVALID_PARAMS", "打印机名称无效");
        return NULL;
    }
    if (!sm_find_program("lp")) {
        set_error(ec, em, "UNSUPPORTED", "未安装 CUPS（找不到 lp）");
        return NULL;
    }
    char tmp[] = "/tmp/ok-de-printer-test-XXXXXX";
    int fd = mkstemp(tmp);
    if (fd < 0) {
        set_error(ec, em, "TEMP_FAILED", "无法创建测试打印文件");
        return NULL;
    }
    char host[256] = "ok-de";
    gethostname(host, sizeof(host) - 1);
    host[sizeof(host) - 1] = 0;
    char text[512];
    snprintf(text, sizeof(text), "ok-de 打印机测试页\n主机：%s\n时间：%s",
             host, "由打印机管理面板发送\n");
    ssize_t wr = write(fd, text, strlen(text));
    close(fd);
    (void)wr;
    char *argv[] = { "lp", "-d", (char *)name, tmp, NULL };
    char *out = NULL; int rc = -1;
    sm_run_status(argv, &out, &rc);
    unlink(tmp);
    if (rc != 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "发送测试页失败：%s",
                 out && *out ? sm_trim_inplace(out) : "lp 执行失败");
        set_error(ec, em, "PRINTER_TEST_FAILED", msg);
        g_free(out);
        return NULL;
    }
    json_object *res = json_object_new_object();
    json_object_object_add(res, "output", json_object_new_string(out ? sm_trim_inplace(out) : ""));
    g_free(out);
    return res;
}

static json_object *sm_printer_jobs(void)
{
    json_object *res = json_object_new_object();
    json_object *arr = json_object_new_array();
    json_object_object_add(res, "jobs", arr);
    if (!sm_find_program("lpstat")) {
        json_object_object_add(res, "available", json_object_new_boolean(0));
        return res;
    }
    json_object_object_add(res, "available", json_object_new_boolean(1));
    char *out = NULL; int rc = -1;
    char *argv[] = { "lpstat", "-W", "not-completed", "-o", NULL };
    sm_run_status(argv, &out, &rc);
    if (out) {
        char **lines = g_strsplit(out, "\n", -1);
        for (int i = 0; lines && lines[i]; i++) {
            char *line = sm_trim_inplace(lines[i]);
            if (!*line || strncmp(line, "no entries", 10) == 0) continue;
            char *f[4] = { NULL, NULL, NULL, NULL };
            int n = 0;
            char *save = NULL;
            for (char *t = strtok_r(line, " \t", &save); t && n < 4; t = strtok_r(NULL, " \t", &save))
                f[n++] = t;
            if (n < 1 || !f[0]) continue;
            const char *id = f[0];
            const char *dash = strrchr(id, '-');
            char pname[128] = "";
            if (dash) {
                size_t l = (size_t)(dash - id);
                if (l >= sizeof(pname)) l = sizeof(pname) - 1;
                memcpy(pname, id, l); pname[l] = 0;
            }
            json_object *o = json_object_new_object();
            json_object_object_add(o, "id", json_object_new_string(id));
            json_object_object_add(o, "printer", json_object_new_string(pname));
            json_object_object_add(o, "user", json_object_new_string(n > 1 ? f[1] : ""));
            json_object_object_add(o, "size", json_object_new_string(n > 2 ? f[2] : ""));
            json_object_array_add(arr, o);
        }
        g_strfreev(lines);
    }
    g_free(out);
    return res;
}

static json_object *sm_printer_cancel(json_object *params, char **ec, char **em)
{
    const char *id = param_str(params, "id");
    if (!sm_valid_job_id(id)) {
        set_error(ec, em, "INVALID_PARAMS", "任务编号无效");
        return NULL;
    }
    if (!sm_find_program("cancel")) {
        set_error(ec, em, "UNSUPPORTED", "未安装 CUPS（找不到 cancel）");
        return NULL;
    }
    char *argv[] = { "cancel", (char *)id, NULL };
    char *out = NULL; int rc = -1;
    sm_run_status(argv, &out, &rc);
    if (rc != 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "取消任务失败：%s",
                 out && *out ? sm_trim_inplace(out) : "cancel 执行失败");
        set_error(ec, em, "PRINTER_CANCEL_FAILED", msg);
        g_free(out);
        return NULL;
    }
    g_free(out);
    json_object *res = json_object_new_object();
    json_object_object_add(res, "id", json_object_new_string(id));
    json_object_object_add(res, "ok", json_object_new_boolean(1));
    return res;
}

static int sm_concrete_printer_uri(const char *uri)
{
    if (!uri || !*uri) return 0;
    if (strstr(uri, "://")) return 1;
    return strncmp(uri, "serial:", 7) == 0 || strncmp(uri, "file:", 5) == 0 ||
           strncmp(uri, "parallel:", 9) == 0 || strncmp(uri, "usb:", 4) == 0 ||
           strncmp(uri, "ipp:", 4) == 0 || strncmp(uri, "ipps:", 5) == 0 ||
           strncmp(uri, "socket:", 7) == 0 || strncmp(uri, "cups-brf:", 9) == 0 ||
           strncmp(uri, "lpd:", 4) == 0 || strncmp(uri, "smb:", 4) == 0;
}

static json_object *sm_printer_devices(void)
{
    json_object *res = json_object_new_object();
    json_object *arr = json_object_new_array();
    json_object_object_add(res, "devices", arr);
    if (!sm_find_program("lpinfo")) {
        json_object_object_add(res, "available", json_object_new_boolean(0));
        return res;
    }
    json_object_object_add(res, "available", json_object_new_boolean(1));
    char *out = NULL; int rc = -1;
    char *argv[] = { "lpinfo", "-v", NULL };
    if (sm_run_status(argv, &out, &rc) == 0 && out) {
        char **lines = g_strsplit(out, "\n", -1);
        int count = 0;
        for (int i = 0; lines && lines[i] && count < 100; i++) {
            char *line = sm_trim_inplace(lines[i]);
            if (!*line) continue;
            char *sp = line;
            while (*sp && !isspace((unsigned char)*sp)) sp++;
            char kind[32];
            char *uri;
            if (!*sp) {
                /* Some backends print a bare URI such as serial:/dev/ttyS0?... */
                if (!sm_concrete_printer_uri(line)) continue;
                char *colon = strchr(line, ':');
                size_t kl = colon ? (size_t)(colon - line) : 0;
                if (kl >= sizeof(kind)) kl = sizeof(kind) - 1;
                memcpy(kind, line, kl); kind[kl] = 0;
                uri = line;
            } else {
                while (*sp && isspace((unsigned char)*sp)) *sp++ = 0;
                snprintf(kind, sizeof(kind), "%s", line);
                uri = sm_trim_inplace(sp);
                if (!sm_concrete_printer_uri(uri)) continue;
            }
            json_object *o = json_object_new_object();
            json_object_object_add(o, "kind", json_object_new_string(kind));
            json_object_object_add(o, "uri", json_object_new_string(uri));
            json_object_array_add(arr, o);
            count++;
        }
        g_strfreev(lines);
    }
    g_free(out);
    return res;
}

/* ------------------------------------------------------------------ */
/* dispatcher                                                         */
/* ------------------------------------------------------------------ */

static json_object *system_mgmt_call(const char *method, json_object *params,
                                     char **err_code, char **err_msg)
{
    if (!method) return NULL;
    if (strcmp(method, "power.status") == 0) return sm_power_status();
    if (strcmp(method, "power.setBrightness") == 0)
        return sm_power_set_brightness(params, err_code, err_msg);
    if (strcmp(method, "power.setGovernor") == 0)
        return sm_power_set_governor(params, err_code, err_msg);
    if (strcmp(method, "power.lock") == 0)
        return sm_power_action("lock", err_code, err_msg);
    if (strcmp(method, "power.suspend") == 0)
        return sm_power_action("suspend", err_code, err_msg);
    if (strcmp(method, "power.reboot") == 0)
        return sm_power_action("reboot", err_code, err_msg);
    if (strcmp(method, "power.shutdown") == 0)
        return sm_power_action("shutdown", err_code, err_msg);

    if (strcmp(method, "network.status") == 0) return sm_network_status();
    if (strcmp(method, "network.connections") == 0) return sm_network_connections();
    if (strcmp(method, "network.wifiScan") == 0)
        return sm_network_wifi_scan(params, err_code, err_msg);
    if (strcmp(method, "network.connect") == 0)
        return sm_network_connect(params, err_code, err_msg);
    if (strcmp(method, "network.disconnect") == 0)
        return sm_network_disconnect(params, err_code, err_msg);
    if (strcmp(method, "network.setNetworking") == 0)
        return sm_network_set_networking(params, err_code, err_msg);

    if (strcmp(method, "printer.list") == 0) return sm_printer_list();
    if (strcmp(method, "printer.add") == 0) return sm_printer_add(params, err_code, err_msg);
    if (strcmp(method, "printer.setDefault") == 0 ||
        strcmp(method, "printer.pause") == 0 ||
        strcmp(method, "printer.resume") == 0 ||
        strcmp(method, "printer.remove") == 0)
        return sm_printer_simple_cmd(method, params, err_code, err_msg);
    if (strcmp(method, "printer.testPrint") == 0)
        return sm_printer_test(params, err_code, err_msg);
    if (strcmp(method, "printer.jobs") == 0) return sm_printer_jobs();
    if (strcmp(method, "printer.cancelJob") == 0)
        return sm_printer_cancel(params, err_code, err_msg);
    if (strcmp(method, "printer.devices") == 0) return sm_printer_devices();

    return NULL;
}
