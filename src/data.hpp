// The model: everything the interface draws. Filled by Collector (real machine) or Demo (made-up one).
#pragma once
#include "sys.hpp"
#include <deque>
#include <map>
#include <set>
#include <unordered_map>

struct Hist {
    std::deque<float> v;
    void add(double x) {
        v.push_back((float)x);
        if (v.size() > 1200) v.pop_front();
    }
};

struct Thread {
    double pct = 0, mhz = 0;
    int core = 0;               // index into Data::cores
    bool online = true;
    Hist h;
};
struct Core {
    double watts = -1, temp = -1, busy = 0;     // -1: the machine does not say
};

struct Gpu {
    string name, vendor, pdev;  // pdev: PCI address, 0000:06:00.0
    bool integrated = false, asleep = false;
    bool partial = false;       // usage is only what our own processes report
    double pct = 0, temp = -1, watts = -1, limit = -1, sclk = -1, mclk = -1, mv = -1, video = -1, fan = -1;
    uint64_t vramUsed = 0, vramTotal = 0, gttUsed = 0, gttTotal = 0;
    Hist h;
};

struct Proc {
    int pid = 0, ppid = 0, nice = 0, threads = 0;
    char state = '?';
    string comm, cmd, user, cgroup;
    uint64_t start = 0, ticks = 0, rss = 0, vram = 0;
    double cpuPct = 0;          // 100 = one full thread
    double gpuPct = 0, watts = 0, wh = 0;
    std::vector<double> gpus;   // usage of each GPU, in %
    bool kernel = false, readable = false, fresh = true, gpuFresh = true;
    unsigned seen = 0;
    std::vector<int> drmFds;
    std::map<string, uint64_t> engines;     // "gpu index/engine class" -> busy time so far
    std::deque<float> h;
};

struct Group {                  // a service, a container, a VM or an application
    string name, kind;          // kind: container, service, app, vm, system
    std::set<string> cgroups;
    int procs = 0;
    double cpuPct = 0, gpuPct = 0, watts = 0, wh = 0;
    uint64_t mem = 0, vram = 0;
    Hist h;
    unsigned seen = 0;
};

struct Mount {
    string dev, path, fs, block;
    uint64_t total = 0, used = 0, avail = 0;
    bool net = false, stale = false;
};
struct Disk {
    string name;
    bool whole = false, fresh = true;
    double rd = 0, wr = 0, busy = 0, temp = -1;
    uint64_t prevRd = 0, prevWr = 0, prevMs = 0;
};
struct Net {
    string name, ip4, ip6;
    bool up = false, fresh = true;
    int speed = 0;
    double rx = 0, tx = 0, topRx = 0, topTx = 0;
    uint64_t totalRx = 0, totalTx = 0;
    Hist hr, ht;
};
struct Temp {
    string label;
    double c = 0, warn = 80, crit = 95;
};
struct Fan {
    string name;
    double rpm = -1, pct = -1;
    bool spun = false;
};
struct Part {                   // one slice of the measured watts
    enum Kind { Cpu, Gpu, Soc, Rest } kind;
    string label;
    double watts;
    bool estimated = false;
};

struct Data {
    string host, cpuName;
    double now = 0, uptime = 0, load[3] = {0, 0, 0};
    double cpu = 0, usr = 0, sys = 0, nice = 0, iowait = 0, cpuTemp = -1;
    double psiCpu = -1, psiMem = -1, psiIo = -1;
    std::vector<Thread> threads;
    std::vector<Core> cores;
    Hist hCpu, hTemp;

    // Power. `source` is empty when the machine gives no reading at all.
    string source, powerHint;
    double wTotal = 0, wCpu = -1, wMax = 0, wh = 0, wSecs = 0, wUnassigned = 0;
    std::vector<Part> parts;
    string limited;             // "power" or "heat" when the chip is holding itself back
    Hist hW;
    double batPct = -1, batWatts = 0;
    bool batCharging = false;

    std::vector<Gpu> gpus;
    std::vector<Fan> fans;
    string fanNote;
    std::vector<Temp> temps;

    uint64_t memTotal = 0, memUsed = 0, memAvail = 0, memCache = 0, memFree = 0, swapTotal = 0, swapUsed = 0;
    Hist hMem;
    std::vector<Mount> mounts;
    std::vector<Disk> disks;
    std::vector<Net> nets;
    string defaultIf;
    std::unordered_map<int, Proc> procs;
    std::map<string, Group> groups;
};
