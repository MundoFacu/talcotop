#include "collect.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <cmath>
#include <dirent.h>
#include <ifaddrs.h>
#include <linux/capability.h>
#include <net/if.h>
#include <pwd.h>
#include <sched.h>
#include <sstream>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

Collector::Collector() : hz(sysconf(_SC_CLK_TCK)), page(sysconf(_SC_PAGESIZE)) {
    char h[256] = "";
    gethostname(h, 255);
    d.host = h;
    discover();
    worker = std::thread(work, sh);
    {
        std::unique_lock l(sh->m);
        sh->cv.wait_for(l, std::chrono::milliseconds(400), [&] { return sh->done; });
    }
    sample();
}

Collector::~Collector() {
    bool alive;
    {
        std::lock_guard l(sh->m);
        sh->stop = true;
        alive = sh->done;
    }
    sh->cv.notify_all();
    // A hung mount cannot be interrupted: let the thread go, it keeps its own data alive.
    if (alive) worker.join();
    else worker.detach();
}

// `make setcap` lets the program read files that only root can. It is needed for one open(), so it is given up right after.
static void drop_capabilities() {
    if (geteuid() == 0) return;
    __user_cap_header_struct h{_LINUX_CAPABILITY_VERSION_3, 0};
    __user_cap_data_struct none[2]{};
    syscall(SYS_capset, &h, none);
}

void Collector::discover() {
    power.open_rapl(slurp("/proc/cpuinfo").find("AuthenticAMD") != string::npos);
    drop_capabilities();
    std::istringstream ci(slurp("/proc/cpuinfo"));
    string l, hardware;
    while (getline(ci, l)) {
        size_t c = l.find(':');
        if (c == string::npos) continue;
        if (starts(l, "model name") && d.cpuName.empty()) d.cpuName = trim(l.substr(c + 1));
        if (starts(l, "Hardware") || starts(l, "Model\t")) hardware = trim(l.substr(c + 1));
    }
    if (d.cpuName.empty()) d.cpuName = hardware;
    for (const char* cut : {" with ", " @ "})
        if (size_t p = d.cpuName.find(cut); p != string::npos) d.cpuName.resize(p);
    for (const char* junk : {"(R)", "(TM)", " CPU", " Processor", "-Core"})
        if (size_t p = d.cpuName.find(junk); p != string::npos) d.cpuName.erase(p, strlen(junk));

    std::vector<std::pair<int, int>> ids, perThread;
    int n = 0;
    for (auto& e : list_dir("/sys/devices/system/cpu"))
        if (starts(e, "cpu") && e.size() > 3 && isdigit((unsigned char)e[3])) n = std::max(n, atoi(e.c_str() + 3) + 1);
    if (!n) n = (int)sysconf(_SC_NPROCESSORS_CONF);
    for (int i = 0; i < n; i++) {
        string t = "/sys/devices/system/cpu/cpu" + std::to_string(i) + "/topology/";
        std::pair<int, int> id{(int)read_num(t + "physical_package_id", 0), (int)read_num(t + "core_id", i)};
        perThread.push_back(id);
        ids.push_back(id);
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    for (auto& id : perThread) {
        Thread t;
        t.core = int(std::lower_bound(ids.begin(), ids.end(), id) - ids.begin());
        d.threads.push_back(t);
    }
    d.cores.resize(ids.size());
    prevCpu.resize(n + 1);

    gpu.init(d);
    power.init(gpu.apuMetrics, gpu.apuWatts);
    sensors.init(d);
    for (auto& e : list_dir("/sys/class/power_supply")) {
        string p = "/sys/class/power_supply/" + e + "/";
        if (read_text(p + "type") == "Battery" && read_text(p + "scope") != "Device" && can_read(p + "capacity")) batteries.push_back(p);
    }
}

// ---- background thread: disk space and container names

static std::vector<Mount> list_mounts() {
    static const std::set<string> local{"ext2", "ext3", "ext4", "btrfs", "xfs", "f2fs", "vfat", "exfat", "ntfs3", "fuseblk", "zfs", "bcachefs", "jfs"};
    std::vector<Mount> r;
    std::set<string> seen;
    std::istringstream f(slurp("/proc/self/mounts"));
    string l;
    while (getline(f, l)) {
        std::istringstream s(l);
        Mount m;
        s >> m.dev >> m.path >> m.fs;
        for (size_t p; (p = m.path.find("\\040")) != string::npos;) m.path.replace(p, 4, " ");
        m.net = m.fs == "cifs" || m.fs == "smb3" || starts(m.fs, "nfs") || m.fs == "fuse.sshfs" || m.fs == "ceph" || m.fs == "9p";
        if (starts(m.path, "/boot") || starts(m.path, "/efi") || starts(m.path, "/snap/")) continue;
        if (!m.net && starts(m.dev, "/dev/")) m.block = base_name(real_path(m.dev));
        if ((m.net || local.count(m.fs)) && seen.insert(m.dev).second) r.push_back(m);
    }
    return r;
}

// Docker and Podman answer the same request on their sockets.
static std::map<string, string> list_containers() {
    std::map<string, string> names;
    if (!g_root.empty()) return names;
    for (const string& path : {string("/var/run/docker.sock"), string("/run/podman/podman.sock"), "/run/user/" + std::to_string(getuid()) + "/podman/podman.sock"}) {
        int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        strncpy(a.sun_path, path.c_str(), sizeof a.sun_path - 1);
        timeval tv{2, 0};
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        string r;
        if (connect(s, (sockaddr*)&a, sizeof a) == 0) {
            const char q[] = "GET /containers/json HTTP/1.0\r\nHost: localhost\r\n\r\n";
            char b[8192];
            ssize_t n;
            if (send(s, q, sizeof q - 1, MSG_NOSIGNAL) > 0)
                while ((n = read(s, b, sizeof b)) > 0 && r.size() < (4u << 20)) r.append(b, n);
        }
        close(s);
        for (size_t p = 0; (p = r.find("\"Id\":\"", p)) != string::npos;) {      // only two fields are needed: no JSON library
            string id = r.substr(p + 6, 64);
            size_t q = r.find("\"Names\":[\"", p);
            if (q == string::npos) break;
            q += 10;
            string name = r.substr(q, r.find('"', q) - q);
            names[id] = starts(name, "/") ? name.substr(1) : name;
            p = q;
        }
    }
    return names;
}

void Collector::work(std::shared_ptr<Shared> sh) {
    for (;;) {
        auto ms = list_mounts();
        {
            std::lock_guard l(sh->m);
            for (auto& m : ms)
                for (auto& o : sh->mounts)
                    if (o.path == m.path && o.dev == m.dev) { m.total = o.total; m.used = o.used; m.avail = o.avail; }
            sh->mounts = ms;
            sh->done = false;
        }
        std::stable_sort(ms.begin(), ms.end(), [](auto& a, auto& b) { return a.net < b.net; });
        for (auto& m : ms) {
            auto update = [&](auto f) {
                std::lock_guard l(sh->m);
                for (auto& o : sh->mounts)
                    if (o.path == m.path) f(o);
                sh->beat = mono_now();
            };
            update([](Mount& o) { o.stale = true; });
            struct statvfs v;
            if (statvfs(m.path.c_str(), &v) != 0) continue;
            update([&](Mount& o) {
                o.total = (uint64_t)v.f_blocks * v.f_frsize;
                o.used = (uint64_t)(v.f_blocks - v.f_bfree) * v.f_frsize;
                o.avail = (uint64_t)v.f_bavail * v.f_frsize;
                o.stale = false;
            });
        }
        bool names;
        {
            std::lock_guard l(sh->m);
            names = sh->wantNames;
            sh->wantNames = false;
        }
        if (names) {
            auto c = list_containers();
            std::lock_guard l(sh->m);
            if (!c.empty()) sh->containers = c;
        }
        std::unique_lock l(sh->m);
        sh->done = true;
        sh->cv.notify_all();
        sh->cv.wait_for(l, std::chrono::seconds(8), [&] { return sh->stop; });
        if (sh->stop) return;
    }
}

// ---- one reader per box

void Collector::cpu() {
    std::istringstream f(slurp("/proc/stat"));
    string l;
    for (auto& c : d.cores) c.busy = 0;
    for (auto& t : d.threads) t.online = false;
    while (getline(f, l) && starts(l, "cpu")) {
        std::istringstream s(l);
        string name;
        s >> name;
        std::array<uint64_t, 8> v{};
        for (auto& x : v) s >> x;
        size_t i = name == "cpu" ? 0 : atoi(name.c_str() + 3) + 1;
        if (i >= prevCpu.size()) continue;
        if (i) d.threads[i - 1].online = true;
        std::array<double, 8> dv;
        double sum = 0;
        for (int k = 0; k < 8; k++) sum += dv[k] = (double)delta(v[k], prevCpu[i][k]);
        prevCpu[i] = v;
        if (sum <= 0) continue;
        double busy = 100 * (sum - dv[3] - dv[4]) / sum;
        if (i) {
            auto& t = d.threads[i - 1];
            t.pct = busy;
            t.h.add(busy);
            d.cores[t.core].busy += busy / 100;
        } else {
            d.cpu = busy;
            d.usr = 100 * dv[0] / sum;
            d.nice = 100 * dv[1] / sum;
            d.sys = 100 * (dv[2] + dv[5] + dv[6] + dv[7]) / sum;
            d.iowait = 100 * dv[4] / sum;
        }
    }
    d.hCpu.add(d.cpu);

    bool freq = false;
    for (size_t i = 0; i < d.threads.size(); i++) {
        d.threads[i].mhz = read_num("/sys/devices/system/cpu/cpu" + std::to_string(i) + "/cpufreq/scaling_cur_freq", 0) / 1000;
        freq |= d.threads[i].mhz > 0;
    }
    if (!freq) {        // virtual machines
        std::istringstream c(slurp("/proc/cpuinfo"));
        size_t i = 0;
        while (getline(c, l))
            if (starts(l, "cpu MHz") && i < d.threads.size()) d.threads[i++].mhz = atof(l.c_str() + l.find(':') + 1);
    }
    sscanf(slurp("/proc/loadavg").c_str(), "%lf %lf %lf", d.load, d.load + 1, d.load + 2);
    d.uptime = read_num("/proc/uptime", 0);
    auto pressure = [](const char* what) {
        string s = slurp(string("/proc/pressure/") + what);
        size_t i = s.find("avg10=");
        return i == string::npos ? -1.0 : atof(s.c_str() + i + 6);
    };
    d.psiCpu = pressure("cpu");
    d.psiMem = pressure("memory");
    d.psiIo = pressure("io");
}

void Collector::memory() {
    std::istringstream f(slurp("/proc/meminfo"));
    std::map<string, uint64_t> m;
    string k, rest;
    uint64_t v;
    while (f >> k >> v) {
        getline(f, rest);
        m[k] = v * 1024;
    }
    d.memTotal = m["MemTotal:"];
    d.memAvail = m["MemAvailable:"];
    d.memFree = m["MemFree:"];
    d.memUsed = delta(d.memTotal, d.memAvail);
    d.memCache = m["Cached:"] + m["Buffers:"] + m["SReclaimable:"];
    d.swapTotal = m["SwapTotal:"];
    d.swapUsed = delta(d.swapTotal, m["SwapFree:"]);
    if (d.memTotal) d.hMem.add(100.0 * d.memUsed / d.memTotal);
}

void Collector::battery() {
    d.batPct = -1;
    d.batWatts = 0;
    d.batCharging = false;
    double sum = 0;
    for (auto& p : batteries) {
        sum += read_num(p + "capacity", 0);
        double w = read_num(p + "power_now");
        if (w < 0) w = std::abs(read_num(p + "current_now", 0)) * read_num(p + "voltage_now", 0) / 1e6;
        d.batWatts += std::abs(w) / 1e6;
        d.batCharging |= read_text(p + "status") == "Charging";
    }
    if (!batteries.empty()) d.batPct = sum / batteries.size();
}

void Collector::disks(double dt) {
    {
        std::lock_guard l(sh->m);
        d.mounts = sh->mounts;
        if (mono_now() - sh->beat > 20)
            for (auto& m : d.mounts) m.stale |= m.net;
    }
    std::istringstream f(slurp("/proc/diskstats"));
    string l;
    std::set<string> live;
    while (getline(f, l)) {
        std::istringstream s(l);
        int major, minor;
        string n;
        uint64_t v[10]{};
        s >> major >> minor >> n;
        for (auto& x : v) s >> x;
        bool whole = exists("/sys/block/" + n + "/device"), wanted = whole;
        for (auto& m : d.mounts) wanted |= m.block == n;
        if (!wanted || (!v[0] && !v[4])) continue;
        live.insert(n);
        auto it = std::find_if(d.disks.begin(), d.disks.end(), [&](auto& x) { return x.name == n; });
        if (it == d.disks.end()) {
            Disk k;
            k.name = n;
            k.whole = whole;
            it = d.disks.insert(d.disks.end(), k);
        }
        if (!it->fresh && dt > 0) {
            it->rd = delta(v[2], it->prevRd) * 512 / dt;
            it->wr = delta(v[6], it->prevWr) * 512 / dt;
            it->busy = std::min(100.0, delta(v[9], it->prevMs) / dt / 10);
        }
        it->fresh = false;
        it->prevRd = v[2];
        it->prevWr = v[6];
        it->prevMs = v[9];
        for (auto& t : d.temps)
            if (t.label == n || (starts(t.label, "nvme") && starts(n, (t.label + "n").c_str()))) it->temp = t.c;
    }
    std::erase_if(d.disks, [&](auto& x) { return !live.count(x.name); });
}

void Collector::nets(double dt) {
    string l;
    d.defaultIf.clear();
    std::istringstream r(slurp("/proc/net/route"));
    while (getline(r, l)) {
        std::istringstream s(l);
        string name, dst;
        s >> name >> dst;
        if (dst == "00000000") { d.defaultIf = name; break; }
    }
    std::map<string, std::pair<string, string>> ips;
    std::set<string> up;
    ifaddrs* all = nullptr;
    if (getifaddrs(&all) == 0) {
        for (auto* p = all; p; p = p->ifa_next) {
            if (p->ifa_flags & IFF_RUNNING) up.insert(p->ifa_name);
            if (!p->ifa_addr) continue;
            char b[64];
            auto& ip = ips[p->ifa_name];
            if (p->ifa_addr->sa_family == AF_INET && ip.first.empty()) {
                inet_ntop(AF_INET, &((sockaddr_in*)p->ifa_addr)->sin_addr, b, sizeof b);
                ip.first = b;
            } else if (p->ifa_addr->sa_family == AF_INET6 && ip.second.empty()) {
                auto& a = ((sockaddr_in6*)p->ifa_addr)->sin6_addr;
                if (IN6_IS_ADDR_LINKLOCAL(&a)) continue;
                inet_ntop(AF_INET6, &a, b, sizeof b);
                ip.second = b;
            }
        }
        freeifaddrs(all);
    }
    std::istringstream f(slurp("/proc/net/dev"));
    getline(f, l);
    getline(f, l);
    std::set<string> live;
    while (getline(f, l)) {
        size_t c = l.find(':');
        if (c == string::npos) continue;
        string n = trim(l.substr(0, c));
        if (starts(n, "veth") || starts(n, "fwbr") || starts(n, "fwln") || starts(n, "fwpr")) continue;     // fw*: Proxmox firewall plumbing
        live.insert(n);
        std::istringstream s(l.substr(c + 1));
        uint64_t v[9]{};
        for (auto& x : v) s >> x;
        auto it = std::find_if(d.nets.begin(), d.nets.end(), [&](auto& x) { return x.name == n; });
        if (it == d.nets.end()) {
            Net k;
            k.name = n;
            k.speed = (int)read_num("/sys/class/net/" + n + "/speed", 0);
            it = d.nets.insert(d.nets.end(), k);
        }
        if (!it->fresh && dt > 0) {
            it->rx = delta(v[0], it->totalRx) / dt;
            it->tx = delta(v[8], it->totalTx) / dt;
        }
        it->fresh = false;
        it->totalRx = v[0];
        it->totalTx = v[8];
        it->up = up.count(n);
        it->ip4 = ips[n].first;
        it->ip6 = ips[n].second;
        it->topRx = std::max(it->topRx, it->rx);
        it->topTx = std::max(it->topTx, it->tx);
        it->hr.add(it->rx);
        it->ht.add(it->tx);
    }
    std::erase_if(d.nets, [&](auto& x) { return !live.count(x.name); });
    auto rank = [&](const Net& x) { return x.name == d.defaultIf ? 0 : x.name == "lo" ? 3 : x.up ? 1 : 2; };
    std::stable_sort(d.nets.begin(), d.nets.end(), [&](auto& a, auto& b) { return rank(a) < rank(b); });
}

// The kernel notes in fdinfo how long each DRM client kept the GPU busy. Other users' processes are not readable.
void Collector::gpu_use(Proc& p, const string& dir, double dt) {
    p.gpus.assign(d.gpus.size(), 0);
    p.vram = 0;
    std::map<string, uint64_t> now, total;
    std::set<string> clients;
    for (int fd : p.drmFds) {
        std::istringstream f(slurp(dir + "fdinfo/" + std::to_string(fd), 16384));
        string l, id, pdev;
        uint64_t resident = 0, legacy = 0;
        std::map<string, uint64_t> mine, mineTotal;
        while (getline(f, l)) {
            size_t c = l.find(':');
            if (c == string::npos) continue;
            string k = l.substr(0, c), v = trim(l.substr(c + 1));
            auto kib = [&] {
                char* unit;
                uint64_t x = strtoull(v.c_str(), &unit, 10);
                string u = trim(unit);
                return u == "KiB" ? x << 10 : u == "MiB" ? x << 20 : x;
            };
            if (k == "drm-client-id") id = v;
            else if (k == "drm-pdev") pdev = v;
            else if (k == "drm-resident-vram" || k == "drm-resident-vram0" || k == "drm-resident-local0") resident += kib();
            else if (k == "drm-memory-vram") legacy = kib();
            else if (starts(k, "drm-engine-capacity-")) continue;
            else if (starts(k, "drm-engine-")) mine[k.substr(11)] = strtoull(v.c_str(), nullptr, 10);
            else if (starts(k, "drm-total-cycles-")) mineTotal[k.substr(17)] = strtoull(v.c_str(), nullptr, 10);
            else if (starts(k, "drm-cycles-")) mine[k.substr(11)] = strtoull(v.c_str(), nullptr, 10);
        }
        if (id.empty() || !clients.insert(pdev + "/" + id).second) continue;    // the same client on several descriptors
        int g = gpu.index_of(pdev);
        if (g < 0) continue;
        p.vram += resident ? resident : legacy;
        for (auto& [e, v] : mine) now[std::to_string(g) + "/" + e] += v;
        for (auto& [e, v] : mineTotal) total[std::to_string(g) + "/t/" + e] = v;
    }
    now.insert(total.begin(), total.end());
    if (!p.gpuFresh && dt > 0)
        for (auto& [k, v] : now) {
            auto old = p.engines.find(k);
            if (k.find("/t/") != string::npos || old == p.engines.end()) continue;
            size_t g = atoi(k.c_str()), slash = k.find('/');
            string t = k.substr(0, slash) + "/t/" + k.substr(slash + 1);
            double use;
            if (auto a = now.find(t); a != now.end()) {     // xe counts GPU cycles, not nanoseconds
                auto b = p.engines.find(t);
                double all = b == p.engines.end() ? 0 : (double)delta(a->second, b->second);
                use = all > 0 ? 100 * delta(v, old->second) / all : 0;
            } else use = delta(v, old->second) / dt / 1e7;
            p.gpus[g] = std::min(100.0, std::max(p.gpus[g], use));      // engines work at the same time: the busiest one counts
        }
    p.gpuFresh = p.drmFds.empty();
    p.engines.swap(now);
}

void Collector::processes(double dt) {
    unsigned me = geteuid();
    bool all = me == 0;
    for (auto& e : list_dir("/proc")) {
        if (e[0] < '0' || e[0] > '9') continue;
        int pid = atoi(e.c_str());
        string dir = "/proc/" + e + "/", s = slurp(dir + "stat", 4096);
        size_t a = s.find('('), b = s.rfind(')');
        if (a == string::npos || b == string::npos || b + 2 >= s.size()) continue;
        char state;
        int ppid;
        unsigned long flags, ut, st;
        long nice, nthreads, rss;
        unsigned long long start;
        if (sscanf(s.c_str() + b + 2, "%c %d %*d %*d %*d %*d %lu %*u %*u %*u %*u %lu %lu %*d %*d %*d %ld %ld %*d %llu %*u %ld",
                   &state, &ppid, &flags, &ut, &st, &nice, &nthreads, &start, &rss) != 9) continue;
        Proc& p = d.procs[pid];
        if (p.pid && p.start != start) p = Proc{};      // the pid was reused
        string comm = s.substr(a + 1, b - a - 1);
        bool born = !p.pid;
        if (born || comm != p.comm) {
            p.pid = pid;
            p.start = start;
            p.comm = comm;
            p.kernel = flags & 0x200000;                // PF_KTHREAD
            string c = slurp(dir + "cmdline", 4096);
            for (auto& ch : c)
                if (!ch) ch = ' ';
            p.cmd = p.kernel ? "[" + comm + "]" : trim(c);
            if (p.cmd.empty()) p.cmd = comm;
            struct stat o;
            unsigned uid = ::stat((g_root + dir).c_str(), &o) == 0 ? o.st_uid : 0;
            auto it = users.find(uid);
            if (it == users.end()) {
                passwd* pw = getpwuid(uid);
                it = users.emplace(uid, pw ? pw->pw_name : std::to_string(uid)).first;
            }
            p.user = it->second;
            p.readable = !p.kernel && (all || uid == me || can_read(dir + "environ"));
        }
        // These rarely change, so they are read again in turns.
        if (born || (gen + pid) % 6 == 0) {
            std::istringstream c(slurp(dir + "cgroup", 8192));
            string l, old = p.cgroup;
            while (getline(c, l))
                if (starts(l, "0::")) p.cgroup = l.substr(3);
            if (p.cgroup != old) learn_guest(p);
        }
        if (p.readable && !d.gpus.empty() && (born || (gen + pid) % 5 == 0)) {
            p.drmFds.clear();
            for (auto& x : list_dir(dir + "fd"))
                if (starts(read_link(dir + "fd/" + x), "/dev/dri/")) p.drmFds.push_back(atoi(x.c_str()));
        }
        uint64_t ticks = ut + st;
        if (dt <= 0) p.cpuPct = 0;
        else if (!p.fresh) p.cpuPct = 100.0 * delta(ticks, p.ticks) / hz / dt;
        else p.cpuPct = start / (double)hz > d.uptime - dt ? std::min(100.0 * nthreads, 100.0 * ticks / hz / dt) : 0;
        p.fresh = false;
        p.ticks = ticks;
        p.ppid = ppid;
        p.state = state;
        p.nice = (int)nice;
        p.threads = (int)nthreads;
        p.rss = (uint64_t)std::max(0L, rss) * page;
        p.seen = gen;
        gpu_use(p, dir, dt);
        auto nv = gpu.nvProcs.equal_range(pid);
        for (auto i = nv.first; i != nv.second; ++i) {
            p.gpus[i->second.gpu] = i->second.pct;
            p.vram += i->second.vram;
        }
        p.gpuPct = 0;
        for (double g : p.gpus) p.gpuPct = std::max(p.gpuPct, g);
        p.h.push_back((float)p.cpuPct);
        if (p.h.size() > 10) p.h.pop_front();
    }
    std::erase_if(d.procs, [&](auto& x) { return x.second.seen != gen; });
    for (size_t g = 0; g < d.gpus.size(); g++) {
        double sum = 0;
        for (auto& [pid, p] : d.procs) sum += p.gpus[g];
        // Firmware counters miss short bursts that the kernel does charge to each process.
        d.gpus[g].pct = std::max(d.gpus[g].pct, std::min(100.0, sum));
        d.gpus[g].h.add(d.gpus[g].pct);
    }
}

// ---- who uses what

// Proxmox VE numbers its guests. The names are where any user can read them: the command line of the VM and the LXC configuration.
void Collector::learn_guest(const Proc& p) {
    string kind, id, name;
    if (p.cgroup.find("qemu.slice/") != string::npos) {
        size_t q = p.cmd.find(" -name ");
        if (q == string::npos) return;
        id = group_name(p.cgroup, {}, &kind);
        name = p.cmd.substr(q + 7);
        if (starts(name, "guest=")) name = name.substr(6);
        name = name.substr(0, name.find_first_of(" ,"));
    } else if (starts(p.cgroup, "/lxc")) {
        id = group_name(p.cgroup, {}, &kind);
        if (kind != "container" || (guests.count(id) && !starts(p.cgroup, "/lxc.monitor"))) return;     // the monitor is new when the LXC restarts
        std::istringstream f(slurp("/var/lib/lxc/" + id.substr(4) + "/config", 65536));
        string l;
        while (getline(f, l))
            if (starts(l, "lxc.uts.name")) name = trim(l.substr(l.find('=') + 1));
    } else return;
    guests[id] = name.empty() || id.substr(id.find(' ') + 1) == name ? id : id + " " + name;
}

string group_name(const string& cg, const std::map<string, string>& containers, string* kind) {
    string leaf = base_name(cg);
    auto unescape = [](string s) {
        for (size_t p = 0; (p = s.find("\\x", p)) != string::npos && p + 4 <= s.size(); p++)
            s.replace(p, 4, 1, (char)strtol(s.substr(p + 2, 2).c_str(), nullptr, 16));
        return s;
    };
    // Before anything else: what runs inside an LXC, Docker included, belongs to that LXC.
    for (const char* pre : {"/lxc/", "/lxc.monitor/", "/lxc.payload.", "/lxc.monitor."})
        if (starts(cg, pre)) {
            *kind = "container";
            string r = cg.substr(strlen(pre));
            return "LXC " + r.substr(0, r.find('/'));
        }
    for (size_t i = 0, run = 0; i <= cg.size(); i++) {      // a 64 digit id: Docker, Podman, containerd, CRI-O
        if (i < cg.size() && isxdigit((unsigned char)cg[i])) { run++; continue; }
        if (run == 64) {
            *kind = "container";
            string id = cg.substr(i - 64, 64);
            auto it = containers.find(id);
            return it == containers.end() ? id.substr(0, 12) : it->second;
        }
        run = 0;
    }
    if (size_t q = cg.find("qemu.slice/"); q != string::npos) {     // Proxmox VE
        *kind = "vm";
        string r = cg.substr(q + 11);
        return "VM " + r.substr(0, r.find('.'));
    }
    if (size_t q = cg.find("machine-qemu"); q != string::npos) {    // libvirt: machine-qemu\x2d1\x2dname.scope
        *kind = "vm";
        string r = unescape(cg.substr(q + 12));
        r = r.substr(0, r.find(".scope"));
        size_t dash = r.find('-', 1);
        return "VM " + (dash == string::npos ? r : r.substr(dash + 1));
    }
    if (leaf == "init.scope") {
        *kind = "system";
        return cg.find("user@") != string::npos ? "systemd (user)" : "systemd";
    }
    if (ends(leaf, ".scope")) {
        leaf.resize(leaf.size() - 6);
        if (starts(leaf, "session-")) {
            *kind = "system";
            return "session " + leaf.substr(8);
        }
        *kind = "app";
        size_t p = leaf.rfind('-');
        if (p != string::npos && p + 1 < leaf.size() && leaf.find_first_not_of("0123456789", p + 1) == string::npos) leaf.resize(p);
        for (const char* pre : {"app-", "gnome-", "flatpak-"})
            if (starts(leaf, pre)) leaf = leaf.substr(strlen(pre));
        leaf = unescape(leaf);
        if (size_t q = leaf.rfind('.'); q != string::npos && q + 1 < leaf.size()) leaf = leaf.substr(q + 1);
        return leaf;
    }
    *kind = starts(cg, "/system.slice") ? "system" : "service";
    if (ends(leaf, ".service")) leaf.resize(leaf.size() - 8);
    leaf = unescape(leaf);
    if (starts(leaf, "app-")) {
        *kind = "app";
        leaf = leaf.substr(4);
        if (size_t at = leaf.find('@'); at != string::npos) leaf.resize(at);
        if (size_t q = leaf.rfind('.'); q != string::npos && q + 1 < leaf.size()) leaf = leaf.substr(q + 1);
    }
    return leaf;
}

// CPU watts are shared by CPU time; a process pinned to some cores pays for those cores. GPU watts are shared by engine time.
// What has no visible owner stays in wUnassigned instead of being spread around.
void Collector::attribute(double dt) {
    bool perCore = false;
    double busy = 0, topCore = 0;
    for (auto& c : d.cores) {
        busy += c.busy;
        perCore |= c.watts >= 0;
        topCore = std::max(topCore, c.watts);
    }
    double pool = std::max(0.0, d.wCpu);
    if (perCore) pool = std::max(0.0, pool - 0.1 * d.cores.size());
    else if (d.wCpu > 0) {
        // A package figure includes what the chip draws doing nothing. That is the lowest value seen, but if talcotop was
        // started with the machine already working there is no such value yet: assume it is at most 30% of the total.
        idleWatts = idleWatts < 0 ? d.wCpu : std::min(idleWatts, d.wCpu);
        pool = d.wCpu - std::min(idleWatts, d.wCpu * (1 - .7 * std::min(1.0, busy)));
    }

    double tied = 0, tiedWatts = 0;
    std::unordered_map<int, double> own;        // W per thread of the pinned processes
    if (perCore && g_root.empty())
        for (auto& [pid, p] : d.procs) {
            if (p.cpuPct < 0.4) continue;
            cpu_set_t m;
            if (sched_getaffinity(pid, sizeof m, &m) != 0 || CPU_COUNT(&m) >= (int)d.threads.size()) continue;
            std::set<int> cores;
            for (size_t i = 0; i < d.threads.size(); i++)
                if (CPU_ISSET(i, &m)) cores.insert(d.threads[i].core);
            double w = 0, b = 0, t = p.cpuPct / 100;
            for (int c : cores) {
                w += std::max(0.0, d.cores[c].watts - .1);
                b += d.cores[c].busy;
            }
            if (b <= 0) continue;
            own[pid] = w / std::max(b, t);
            tied += t;
            tiedWatts += t * own[pid];
        }
    if (tiedWatts > pool && tiedWatts > 0) {
        for (auto& o : own) o.second *= pool / tiedWatts;
        tiedWatts = pool;
    }
    double free = std::max(busy - tied, 0.0), density = free > 0.02 ? (pool - tiedWatts) / free : 0;
    if (perCore) density = std::min(density, topCore);      // one thread cannot use more than the busiest core

    size_t ng = d.gpus.size();
    std::vector<double> perUse(ng, 0);          // W for each 100% of that GPU
    double gpuPool = 0;
    for (size_t g = 0; g < ng; g++) {
        double sum = 0, w = d.gpus[g].watts;
        for (auto& [pid, p] : d.procs) sum += p.gpus[g] / 100;
        if (w <= 0) continue;
        if (d.gpus[g].integrated) w = std::max(0.0, w - 1.5);       // the shared cache is in there too
        gpuPool += w;
        // Nearly idle, most of its watts are not due to anyone; from 20% on they belong to whoever is using it.
        double use = std::max(sum, d.gpus[g].pct / 100);
        perUse[g] = w * std::min(1.0, use * 5) / std::max(use, 0.01);
    }

    std::map<string, string> names;
    {
        std::lock_guard l(sh->m);
        names = sh->containers;
    }
    struct Sum {
        std::set<string> cgroups;
        string kind;
        double cpu = 0, cpuW = 0, gpu = 0, gpuW = 0;
        int n = 0;
        uint64_t rss = 0, vram = 0;
    };
    std::map<string, Sum> sums;
    bool unknown = false;
    for (auto& [pid, p] : d.procs) {
        auto o = own.find(pid);
        double cw = p.cpuPct / 100 * (o == own.end() ? density : o->second), gw = 0;
        for (size_t g = 0; g < ng; g++) gw += p.gpus[g] / 100 * perUse[g];
        p.watts = cw + gw;
        if (dt > 0) p.wh += p.watts * dt / 3600;
        string kind, name;
        if (p.kernel) { name = "kernel"; kind = "system"; }
        else if (p.cgroup.empty() || p.cgroup == "/") { name = p.comm; kind = "app"; }     // no systemd: group by program
        else name = group_name(p.cgroup, names, &kind);
        if (auto g = guests.find(name); g != guests.end()) name = g->second;
        unknown |= kind == "container" && name.size() == 12 && !names.count(name);
        Sum& x = sums[name];
        x.kind = kind;
        if (!p.kernel && p.cgroup != "/" && !p.cgroup.empty()) x.cgroups.insert(p.cgroup);
        x.cpu += p.cpuPct;
        x.cpuW += cw;
        x.gpu += p.gpuPct;
        x.gpuW += gw;
        x.n++;
        x.rss += p.rss;
        x.vram += p.vram;
    }
    if (unknown && gen % 5 == 1) {
        std::lock_guard l(sh->m);
        sh->wantNames = true;
    }

    std::unordered_map<string, uint64_t> usec;
    double given = 0;
    for (auto& [name, x] : sums) {
        Group& g = d.groups[name];
        g.name = name;
        g.kind = x.kind;
        g.procs = x.n;
        g.cgroups = x.cgroups;
        g.seen = gen;
        double cpu = 0;
        uint64_t mem = 0;
        bool haveCpu = !x.cgroups.empty() && dt > 0, haveMem = !x.cgroups.empty();
        for (auto& c : x.cgroups) {
            // The cgroup also counts processes that were born and died between two samples.
            string dir = "/sys/fs/cgroup" + c, s = slurp(dir + "/cpu.stat", 512);
            size_t i = s.find("usage_usec ");
            if (i == string::npos) haveCpu = false;
            else {
                uint64_t u = usec[c] = strtoull(s.c_str() + i + 11, nullptr, 10);
                auto old = cgroupUsec.find(c);
                if (old == cgroupUsec.end()) haveCpu = false;
                else if (dt > 0) cpu += delta(u, old->second) / dt / 1e4;
            }
            s = slurp(dir + "/memory.stat", 4096);
            if (s.empty()) haveMem = false;
            std::istringstream f(s);
            string k;
            uint64_t v;
            while (f >> k >> v)
                if (k == "anon" || k == "shmem" || k == "file_mapped") mem += v;
        }
        double w = x.cpuW;
        if (haveCpu) w = x.cpu < cpu * .2 || x.cpu < .01 ? cpu / 100 * density : x.cpuW * cpu / x.cpu;
        g.cpuPct = haveCpu ? cpu : x.cpu;
        g.gpuPct = std::min(100.0, x.gpu);
        g.mem = haveMem ? mem : x.rss;
        g.vram = x.vram;
        g.watts = w + x.gpuW;
        given += g.watts;
    }
    cgroupUsec.swap(usec);
    double most = pool + gpuPool;
    if (given > most && given > 0)
        for (auto& [name, g] : d.groups) g.watts *= most / given;
    d.wUnassigned = std::max(0.0, most - given);
    for (auto it = d.groups.begin(); it != d.groups.end();) {
        Group& g = it->second;
        if (g.seen != gen) {
            if (g.wh < 0.0005) { it = d.groups.erase(it); continue; }
            g.cpuPct = g.gpuPct = g.watts = 0;      // gone, but what it used stays on the list
            g.procs = 0;
            g.mem = g.vram = 0;
        }
        if (dt > 0) g.wh += g.watts * dt / 3600;
        g.h.add(g.watts);
        ++it;
    }
}

void Collector::sample() {
    double t = mono_now(), dt = prev > 0 ? t - prev : 0;
    prev = t;
    gen++;
    d.now = wall_now();
    cpu();
    gpu.sample(d, dt);
    power.sample(d, dt);
    d.wTotal = 0;
    for (auto& p : d.parts) d.wTotal += p.watts;
    bool discrete = false;
    for (size_t i = 0; i < d.gpus.size(); i++)
        if (!d.gpus[i].integrated && d.gpus[i].watts > 0) {
            d.parts.push_back({Part::Gpu, d.gpus.size() > 1 ? "GPU " + std::to_string(i + 1) : "GPU", d.gpus[i].watts});
            d.wTotal += d.gpus[i].watts;
            discrete = true;
        }
    if (d.source.empty() && discrete) d.source = "GPU";
    if (!d.source.empty()) {
        if (dt > 0) {
            d.wh += d.wTotal * dt / 3600;
            d.wSecs += dt;
        }
        d.wMax = std::max(d.wMax, d.wTotal);
        d.hW.add(d.wTotal);
    }
    sensors.sample(d, power.tempSoc);
    memory();
    battery();
    disks(dt);
    nets(dt);
    processes(dt);
    attribute(dt);
}
