#include "demo.hpp"
#include <algorithm>
#include <cmath>

namespace {
struct App {
    const char *group, *kind, *comm, *cmd, *user;
    double cpu, gpu;        // 100 = one thread; % of the first GPU
    int mb, vramMb, threads;
};
const App APPS[] = {
    {"blender", "app", "blender", "blender --background scene.blend --render-anim", "ada", 310, 88, 4200, 5300, 41},
    {"jellyfin", "container", "ffmpeg", "ffmpeg -hwaccel vaapi -i movie.mkv -c:v h264_vaapi out.ts", "media", 95, 6, 380, 410, 17},
    {"jellyfin", "container", "jellyfin", "jellyfin --webdir /usr/share/jellyfin-web", "media", 9, 0, 610, 0, 52},
    {"postgres", "container", "postgres", "postgres: app shop SELECT", "postgres", 62, 0, 890, 0, 1},
    {"postgres", "container", "postgres", "postgres: checkpointer", "postgres", 4, 0, 160, 0, 1},
    {"firefox", "app", "firefox", "firefox", "ada", 34, 3, 1500, 320, 118},
    {"firefox", "app", "Web Content", "firefox -contentproc -childID 7 tab", "ada", 21, 0, 640, 0, 29},
    {"make", "app", "cc1plus", "cc1plus -O2 -Wall engine.cpp", "ada", 99, 0, 510, 0, 1},
    {"make", "app", "cc1plus", "cc1plus -O2 -Wall physics.cpp", "ada", 97, 0, 470, 0, 1},
    {"make", "app", "make", "make -j2", "ada", 1, 0, 12, 0, 1},
    {"nginx", "container", "nginx", "nginx: worker process", "www-data", 7, 0, 48, 0, 1},
    {"gnome-shell", "service", "gnome-shell", "gnome-shell", "ada", 14, 2, 420, 260, 24},
    {"pipewire", "service", "pipewire", "pipewire", "ada", 3, 0, 24, 0, 3},
    {"VM debian", "vm", "qemu-system-x86", "qemu-system-x86_64 -name debian -m 4096 -smp 4", "libvirt-qemu", 28, 0, 4100, 0, 9},
    {"NetworkManager", "system", "NetworkManager", "NetworkManager --no-daemon", "root", .4, 0, 19, 0, 4},
    {"systemd", "system", "systemd", "systemd", "root", .3, 0, 14, 0, 1},
    {"sshd", "system", "sshd", "sshd: listener", "root", 0, 0, 7, 0, 1},
};
// Waves of different lengths look alive and give the same picture every time.
double wave(double t, int seed, double lo, double hi) {
    double s = std::sin(t / 7 + seed * 1.7) * .5 + std::sin(t / 2.3 + seed * 2.9) * .3 + std::sin(t / 31 + seed) * .2;
    return lo + (hi - lo) * (s + 1) / 2;
}
const uint64_t MB = 1ull << 20, GB = 1ull << 30;
}

Demo::Demo() {
    d.host = "workstation";
    d.cpuName = "AMD Ryzen 7 7840HS";
    d.uptime = 3 * 86400 + 5 * 3600;
    d.cores.resize(8);
    d.threads.resize(16);
    for (int i = 0; i < 16; i++) d.threads[i].core = i / 2;
    d.source = "gpu_metrics";
    d.memTotal = 32 * GB;
    d.swapTotal = 8 * GB;

    Gpu a, b;
    a.name = "GeForce RTX 4060 Laptop GPU";
    a.vendor = "nvidia";
    a.vramTotal = 8 * GB;
    a.limit = 100;
    b.name = "Radeon 780M";
    b.vendor = "amd";
    b.integrated = true;
    b.vramTotal = 2 * GB;
    b.gttTotal = 15 * GB;
    d.gpus = {a, b};
    d.fans = {{"CPU fan"}, {"GPU fan"}, {"case fan"}};
    d.mounts = {{"/dev/nvme0n1p2", "/", "ext4", "nvme0n1p2", 930 * GB, 512 * GB, 371 * GB},
                {"/dev/sda1", "/data", "btrfs", "sda1", 3700 * GB, 2900 * GB, 800 * GB},
                {"nas:/media", "/mnt/media", "nfs4", "", 7300 * GB, 5100 * GB, 2200 * GB, true}};
    Disk n, s;
    n.name = "nvme0n1";
    s.name = "sda";
    n.whole = s.whole = true;
    d.disks = {n, s};
    Net e, w;
    e.name = "enp4s0";
    e.ip4 = "192.0.2.10";       // address reserved for documentation
    e.up = true;
    e.speed = 2500;
    e.totalRx = 84 * GB;
    e.totalTx = 12 * GB;
    w.name = "wlan0";
    d.nets = {e, w};
    d.defaultIf = e.name;

    int pid = 1200;
    for (auto& x : APPS) {
        Proc p;
        p.pid = pid += 37;
        p.ppid = 1;
        p.comm = x.comm;
        p.cmd = x.cmd;
        p.user = x.user;
        p.state = x.cpu > 50 ? 'R' : 'S';
        p.threads = x.threads;
        p.rss = x.mb * MB;
        p.vram = x.vramMb * MB;
        p.cgroup = string("/demo/") + x.group;
        d.procs[p.pid] = p;
    }
    for (int i = 0; i < 400; i++) sample(2);
}

void Demo::sample(double dt) {
    t += dt;
    d.uptime += dt;
    d.now = wall_now();
    for (auto& [k, g] : d.groups) {
        g.cpuPct = g.gpuPct = g.watts = 0;
        g.mem = g.vram = 0;
        g.procs = 0;
    }
    int pid = 1200, seed = 0;
    double cpuW = 0, gpuW = 0, total = 0;
    for (auto& x : APPS) {
        Proc& p = d.procs[pid += 37];
        seed++;
        p.cpuPct = x.cpu * wave(t, seed, .8, x.threads == 1 ? 1 : 1.2);
        p.gpuPct = x.gpu * wave(t, seed, .85, 1.1);
        p.gpus = {p.gpuPct, x.gpu > 5 && x.gpu < 50 ? 31.0 : 0};
        double c = p.cpuPct / 100 * 4.1, g = p.gpuPct / 100 * 66;
        p.watts = c + g;
        p.wh += p.watts * dt / 3600;
        p.h.push_back((float)std::min(100.0, p.cpuPct));
        if (p.h.size() > 10) p.h.pop_front();
        total += p.cpuPct;
        cpuW += c;
        gpuW += g;
        Group& q = d.groups[x.group];
        q.name = x.group;
        q.kind = x.kind;
        q.cgroups = {p.cgroup};
        q.procs++;
        q.cpuPct += p.cpuPct;
        q.gpuPct = std::min(100.0, q.gpuPct + p.gpuPct);
        q.watts += p.watts;
        q.mem += p.rss;
        q.vram += p.vram;
    }
    for (auto& [k, g] : d.groups) {
        g.wh += g.watts * dt / 3600;
        g.h.add(g.watts);
    }

    for (int i = 0; i < 16; i++) {
        auto& a = d.threads[i];
        double even = total / 16;
        a.pct = i == 5 || i == 11 ? wave(t, i, 93, 100) : std::clamp(even * wave(t, i, .25, 1.35), 0.0, 100.0);
        a.mhz = 2200 + a.pct * 27;
        a.h.add(a.pct);
    }
    double sum = 0;
    for (auto& a : d.threads) sum += a.pct;
    for (int i = 0; i < 8; i++) {
        double busy = d.threads[2 * i].pct + d.threads[2 * i + 1].pct;
        d.cores[i].busy = busy / 100;
        d.cores[i].watts = .2 + cpuW * busy / sum;
        d.cores[i].temp = 48 + busy / 6 + wave(t, i + 40, 0, 4);
    }
    d.cpu = sum / 16;
    d.usr = d.cpu * .86;
    d.sys = d.cpu * .13;
    d.iowait = .6;
    d.cpuTemp = 58 + d.cpu * .4;
    d.hCpu.add(d.cpu);
    d.hTemp.add(d.cpuTemp);
    d.load[0] = total / 100;
    d.load[1] = total / 108;
    d.load[2] = total / 124;
    d.psiCpu = 2;
    d.psiMem = 0;
    d.psiIo = 1;

    Gpu &a = d.gpus[0], &b = d.gpus[1];
    a.pct = std::min(100.0, gpuW / 66 * 100);
    a.watts = gpuW + 9;
    a.temp = 71 + wave(t, 3, 0, 3);
    a.sclk = 2370 + wave(t, 4, 0, 60);
    a.mclk = 8001;
    a.fan = 58;
    a.vramUsed = 6300 * MB;
    b.pct = wave(t, 9, 22, 40);
    b.watts = 3.1;
    b.temp = 55;
    b.sclk = 1100;
    b.mclk = 2800;
    b.vramUsed = 480 * MB;
    b.gttUsed = 610 * MB;
    a.h.add(a.pct);
    b.h.add(b.pct);

    d.wCpu = cpuW + 1.6;
    d.parts = {{Part::Cpu, "CPU", d.wCpu}, {Part::Gpu, "GPU", b.watts + a.watts}, {Part::Soc, "SoC", 4.2}, {Part::Rest, "other", 3.1}};
    d.wTotal = 0;
    for (auto& p : d.parts) d.wTotal += p.watts;
    d.wUnassigned = 1.1;
    d.wh += d.wTotal * dt / 3600;
    d.wSecs += dt;
    d.wMax = std::max(d.wMax, d.wTotal);
    d.hW.add(d.wTotal);

    double rpm[] = {wave(t, 1, 2650, 2800), wave(t, 2, 3010, 3130), 890}, pct[] = {54, 58, 35};
    for (int i = 0; i < 3; i++) {
        d.fans[i].rpm = rpm[i];
        d.fans[i].pct = pct[i];
        d.fans[i].spun = true;
    }
    d.temps = {{"CPU", d.cpuTemp, 85, 95}, {"GPU 1", a.temp, 80, 95}, {"GPU 2", b.temp, 80, 95}, {"nvme0", 47, 70, 80}, {"sda", 36, 50, 60}, {"RAM 1", 44, 70, 85}};
    d.memUsed = (uint64_t)(wave(t, 5, 17.2, 17.8) * GB);
    d.memAvail = d.memTotal - d.memUsed;
    d.memCache = 11 * GB;
    d.memFree = d.memTotal - d.memUsed - 10 * GB;
    d.swapUsed = 300 * MB;
    d.hMem.add(100.0 * d.memUsed / d.memTotal);
    d.disks[0].rd = wave(t, 6, 2, 90) * MB;
    d.disks[0].wr = wave(t, 7, 1, 40) * MB;
    d.disks[0].busy = wave(t, 6, 3, 38);
    d.disks[0].temp = 47;
    d.disks[1].rd = wave(t, 8, 6, 14) * MB;
    d.disks[1].busy = 12;
    d.disks[1].temp = 36;
    Net& n = d.nets[0];
    n.rx = wave(t, 11, .2, 22) * MB;
    n.tx = wave(t, 12, 1, 7) * MB;
    n.totalRx += (uint64_t)(n.rx * dt);
    n.totalTx += (uint64_t)(n.tx * dt);
    n.topRx = std::max(n.topRx, n.rx);
    n.topTx = std::max(n.topTx, n.tx);
    n.hr.add(n.rx);
    n.ht.add(n.tx);
}
