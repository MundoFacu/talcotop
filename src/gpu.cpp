#include "gpu.hpp"
#include "power.hpp"
#include <algorithm>
#include <cstdlib>
#include <dlfcn.h>
#include <sstream>

namespace {
// The parts of nvml.h we need. NVML keeps its ABI stable, so this avoids a build dependency.
using NvDev = void*;
struct NvUtil { unsigned gpu, memory; };
struct NvMem { unsigned long long total, free, used; };
struct NvProcInfo { unsigned pid; unsigned long long mem; unsigned gi, ci; };
struct NvSample { unsigned pid; unsigned long long at; unsigned sm, mem, enc, dec; };

string pci_name(const string& vendor, const string& device, const string& revision) {
    auto hex = [](const string& s) { return starts(s, "0x") ? s.substr(2) : s; };
    string v = hex(vendor), dev = hex(device), rev = hex(revision);
    auto up = [](string s) { for (auto& c : s) c = toupper((unsigned char)c); return s; };
    if (v == "1002") {      // libdrm knows the commercial name by revision
        std::istringstream f(slurp("/usr/share/libdrm/amdgpu.ids"));
        string l;
        while (getline(f, l))
            if (starts(l, (up(dev) + ",").c_str())) {
                size_t a = l.find(','), b = l.find(',', a + 1);
                if (b != string::npos && up(trim(l.substr(a + 1, b - a - 1))) == up(rev)) return trim(l.substr(b + 1));
            }
    }
    for (const char* path : {"/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids"}) {
        std::istringstream f(slurp(path, 4 << 20));
        string l;
        bool mine = false;
        while (getline(f, l)) {
            if (l.empty() || l[0] == '#') continue;
            if (l[0] != '\t') mine = starts(l, v.c_str());
            else if (mine && l.size() > 7 && l[1] != '\t' && l.compare(1, 4, dev) == 0) {
                string n = trim(l.substr(5));
                size_t a = n.rfind('['), b = n.rfind(']');
                return a != string::npos && b != string::npos && b > a ? n.substr(a + 1, b - a - 1) : n;
            }
        }
    }
    return "GPU " + v + ":" + dev;
}

string hwmon_of(const string& dev) {
    auto l = list_dir(dev + "hwmon");
    return l.empty() ? "" : dev + "hwmon/" + l[0] + "/";
}
double watts_of(const string& hw) {
    double w = read_num(hw + "power1_average");
    if (w < 0) w = read_num(hw + "power1_input");
    return w < 0 ? -1 : w / 1e6;
}
double active_mhz(const string& table) {        // "1: 700Mhz *"
    std::istringstream f(slurp(table, 4096));
    string l;
    while (getline(f, l))
        if (l.find('*') != string::npos) {
            size_t c = l.find(':');
            return c == string::npos ? -1 : atof(l.c_str() + c + 1);
        }
    return -1;
}
bool asleep(const string& dev) { return read_text(dev + "power/runtime_status") == "suspended"; }
}

template <class F> F GpuReader::sym(const char* name) const { return nvml ? (F)dlsym(nvml, name) : nullptr; }

GpuReader::~GpuReader() {
    if (auto f = sym<int (*)()>("nvmlShutdown")) f();
}

int GpuReader::index_of(const string& pdev) const {
    auto it = byPci.find(pdev);
    return it != byPci.end() ? it->second : devs.size() == 1 ? 0 : -1;
}

void GpuReader::init(Data& d) {
    bool nvidia = false;
    for (auto& c : list_dir("/sys/class/drm")) {
        if (!starts(c, "card") || c.find('-') != string::npos) continue;
        string card = "/sys/class/drm/" + c + "/", dev = card + "device/", vendor = read_text(dev + "vendor");
        if (vendor == "0x10de") nvidia = true;
        if (vendor != "0x1002" && vendor != "0x8086") continue;
        Gpu g;
        Dev k;
        g.vendor = k.vendor = vendor == "0x1002" ? "amd" : "intel";
        k.dev = dev;
        k.card = card;
        k.hwmon = hwmon_of(dev);
        std::istringstream f(slurp(dev + "uevent", 4096));
        string l;
        while (getline(f, l))
            if (starts(l, "PCI_SLOT_NAME=")) g.pdev = trim(l.substr(14));
        g.name = read_text(dev + "product_name");
        if (g.name.empty()) g.name = pci_name(vendor, read_text(dev + "device"), read_text(dev + "revision"));
        if (starts(g.name, "AMD ")) g.name = g.name.substr(4);
        if (g.vendor == "amd") {
            if (!can_read(dev + "gpu_busy_percent")) continue;
            Apu a;
            g.integrated = !asleep(dev) && parse_gpu_metrics(slurp(dev + "gpu_metrics", 4096), a);
            if (g.integrated && apuMetrics.empty()) {
                apuMetrics = dev + "gpu_metrics";
                if (!k.hwmon.empty()) apuWatts = k.hwmon + (exists(k.hwmon + "power1_average") ? "power1_average" : "power1_input");
            }
        } else {
            g.integrated = k.hwmon.empty() || !exists(k.hwmon + "energy1_input");
            g.partial = true;
        }
        if (!g.pdev.empty()) byPci[g.pdev] = (int)devs.size();
        devs.push_back(k);
        d.gpus.push_back(g);
    }
    // Loading NVML wakes the card up, so a laptop GPU that is powered off stays that way.
    for (auto& p : list_dir("/sys/bus/pci/devices")) {
        string dev = "/sys/bus/pci/devices/" + p + "/";
        if (read_text(dev + "vendor") == "0x10de" && starts(read_text(dev + "class"), "0x03")) {
            if (!asleep(dev)) { nvidia = true; continue; }
            Gpu g;
            g.vendor = "nvidia";
            g.name = pci_name("0x10de", read_text(dev + "device"), "");
            g.pdev = p;
            g.asleep = true;
            Dev k;
            k.vendor = "off";
            k.dev = dev;
            devs.push_back(k);
            d.gpus.push_back(g);
        }
    }
    if (nvidia || exists("/proc/driver/nvidia/version") || secure_getenv("TALCOTOP_NVML")) init_nvidia(d);
}

void GpuReader::init_nvidia(Data& d) {
    const char* custom = secure_getenv("TALCOTOP_NVML");
    nvml = dlopen(custom ? custom : "libnvidia-ml.so.1", RTLD_LAZY | RTLD_LOCAL);
    auto start = sym<int (*)()>("nvmlInit_v2");
    auto count = sym<int (*)(unsigned*)>("nvmlDeviceGetCount_v2");
    unsigned n = 0;
    if (!start || start() != 0 || !count || count(&n) != 0) return;
    auto name = sym<int (*)(NvDev, char*, unsigned)>("nvmlDeviceGetName");
    auto handle = sym<int (*)(unsigned, NvDev*)>("nvmlDeviceGetHandleByIndex_v2");
    for (unsigned i = 0; i < n; i++) {
        NvDev h = nullptr;
        if (!handle || handle(i, &h) != 0) continue;
        char b[96] = "NVIDIA GPU";
        if (name) name(h, b, sizeof b);
        Gpu g;
        g.vendor = "nvidia";
        g.name = starts(b, "NVIDIA ") ? b + 7 : b;
        Dev k;
        k.vendor = "nvidia";
        k.nv = (int)i;
        devs.push_back(k);
        d.gpus.push_back(g);
    }
}

void GpuReader::sample_nvidia(Data& d) {
    nvProcs.clear();
    if (!nvml) return;
    auto handle = sym<int (*)(unsigned, NvDev*)>("nvmlDeviceGetHandleByIndex_v2");
    auto util = sym<int (*)(NvDev, NvUtil*)>("nvmlDeviceGetUtilizationRates");
    auto mem = sym<int (*)(NvDev, NvMem*)>("nvmlDeviceGetMemoryInfo");
    auto temp = sym<int (*)(NvDev, int, unsigned*)>("nvmlDeviceGetTemperature");
    auto clock = sym<int (*)(NvDev, int, unsigned*)>("nvmlDeviceGetClockInfo");
    auto power = sym<int (*)(NvDev, unsigned*)>("nvmlDeviceGetPowerUsage");
    auto limit = sym<int (*)(NvDev, unsigned*)>("nvmlDeviceGetEnforcedPowerLimit");
    auto fan = sym<int (*)(NvDev, unsigned*)>("nvmlDeviceGetFanSpeed");
    auto use = sym<int (*)(NvDev, NvSample*, unsigned*, unsigned long long)>("nvmlDeviceGetProcessUtilization");
    using List = int (*)(NvDev, unsigned*, NvProcInfo*);
    List lists[] = {sym<List>("nvmlDeviceGetComputeRunningProcesses_v3"), sym<List>("nvmlDeviceGetGraphicsRunningProcesses_v3")};
    unsigned long long newest = nvSince;
    for (size_t i = 0; i < devs.size(); i++) {
        if (devs[i].nv < 0) continue;
        NvDev h = nullptr;
        if (!handle || handle(devs[i].nv, &h) != 0) continue;
        Gpu& g = d.gpus[i];
        unsigned v;
        NvUtil u;
        NvMem m;
        if (util && util(h, &u) == 0) g.pct = u.gpu;
        if (mem && mem(h, &m) == 0) { g.vramUsed = m.used; g.vramTotal = m.total; }
        if (temp && temp(h, 0, &v) == 0) g.temp = v;
        if (clock && clock(h, 0, &v) == 0) g.sclk = v;
        if (clock && clock(h, 2, &v) == 0) g.mclk = v;
        if (power && power(h, &v) == 0) g.watts = v / 1000.0;
        if (limit && limit(h, &v) == 0) g.limit = v / 1000.0;
        if (fan && fan(h, &v) == 0) g.fan = v;
        std::map<int, NvProc> ps;
        for (auto f : lists) {
            std::vector<NvProcInfo> l(256);
            unsigned n = (unsigned)l.size();
            if (!f || f(h, &n, l.data()) != 0) continue;
            for (unsigned j = 0; j < n && j < l.size(); j++) {
                auto& p = ps[(int)l[j].pid];
                if (l[j].mem != ~0ull) p.vram = std::max<uint64_t>(p.vram, l[j].mem);
            }
        }
        std::vector<NvSample> s(256);
        unsigned n = (unsigned)s.size();
        if (use && use(h, s.data(), &n, nvSince) == 0) {
            std::map<int, std::pair<double, int>> avg;
            for (unsigned j = 0; j < n && j < s.size(); j++) {
                if (!s[j].pid || s[j].sm > 100) continue;
                avg[(int)s[j].pid].first += s[j].sm;
                avg[(int)s[j].pid].second++;
                newest = std::max(newest, s[j].at);
            }
            for (auto& [pid, a] : avg) ps[pid].pct = a.first / a.second;
        }
        for (auto& [pid, p] : ps) {
            p.gpu = (int)i;
            nvProcs.emplace(pid, p);
        }
    }
    nvSince = newest;
}

void GpuReader::sample(Data& d, double dt) {
    for (size_t i = 0; i < devs.size(); i++) {
        Dev& k = devs[i];
        Gpu& g = d.gpus[i];
        if (k.vendor == "off") { g.asleep = asleep(k.dev); continue; }
        if (k.vendor == "nvidia") continue;
        if ((g.asleep = !g.integrated && asleep(k.dev))) {
            g.pct = g.watts = 0;
            continue;
        }
        const string &p = k.dev, &hw = k.hwmon;
        if (!hw.empty()) {
            if (double t = read_num(hw + "temp1_input"); t > 0) g.temp = t / 1000;
            if (!g.integrated) g.watts = watts_of(hw);
            if (double l = read_num(hw + "power1_cap"); l > 0) g.limit = l / 1e6;
        }
        if (k.vendor == "amd") {
            g.pct = std::max(0.0, read_num(p + "gpu_busy_percent", 0));
            g.video = read_num(p + "vcn_busy_percent");
            g.vramUsed = (uint64_t)read_num(p + "mem_info_vram_used", 0);
            g.vramTotal = (uint64_t)read_num(p + "mem_info_vram_total", 0);
            g.gttUsed = (uint64_t)read_num(p + "mem_info_gtt_used", 0);
            g.gttTotal = (uint64_t)read_num(p + "mem_info_gtt_total", 0);
            double hz = hw.empty() ? -1 : read_num(hw + "freq1_input");
            g.sclk = hz >= 0 ? hz / 1e6 : active_mhz(p + "pp_dpm_sclk");
            g.mclk = active_mhz(p + "pp_dpm_mclk");
            if (!hw.empty()) g.mv = read_num(hw + "in0_input");
        } else {
            g.sclk = read_num(k.card + "gt_act_freq_mhz");
            if (g.sclk < 0) g.sclk = read_num(p + "tile0/gt0/freq0/act_freq");
            double uj = hw.empty() ? -1 : read_num(hw + "energy1_input");
            if (uj >= 0) {
                if (k.lastEnergy >= 0 && dt > 0 && uj >= k.lastEnergy) g.watts = (uj - k.lastEnergy) / 1e6 / dt;
                k.lastEnergy = uj;
            }
            g.pct = 0;      // Intel has no global counter for normal users: it is added up from the processes we can read
        }
    }
    sample_nvidia(d);
}
