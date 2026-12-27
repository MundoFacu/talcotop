#include "power.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>

namespace {
uint16_t u16(const string& s, size_t o) { return (uint8_t)s[o] | (uint8_t)s[o + 1] << 8; }
uint32_t u32(const string& s, size_t o) { return u16(s, o) | (uint32_t)u16(s, o + 2) << 16; }

struct Reader {
    const string& r;
    // Fields the chip does not support are all ones.
    double w(size_t o, double k) const { uint16_t x = u16(r, o); return x == 0xffff ? -1 : x * k; }
    double d(size_t o, double k) const { uint32_t x = u32(r, o); return x == 0xffffffff ? -1 : x * k; }
    std::vector<double> list(size_t o, int n, double k) const {
        std::vector<double> v;
        for (int i = 0; i < n; i++) v.push_back(w(o + 2 * i, k));
        return v;
    }
};
}

// Layouts: struct gpu_metrics_v2_1 and gpu_metrics_v3_0 in the kernel's kgd_pp_interface.h.
bool parse_gpu_metrics(const string& r, Apu& a) {
    a = Apu{};
    if (r.size() < 4 || u16(r, 0) > r.size()) return false;
    int format = (uint8_t)r[2], content = (uint8_t)r[3];
    Reader f{r};
    if (format == 2 && content >= 1 && content <= 4 && r.size() >= 112) {
        a.tempGfx = f.w(4, .01);
        a.tempSoc = f.w(6, .01);
        a.coreT = f.list(8, 8, .01);
        a.act = f.w(28, .01);
        a.socket = f.w(40, .001);
        a.cpu = f.w(42, .001);
        a.soc = f.w(44, .001);
        a.gfx = f.w(46, .001);
        a.coreW = f.list(48, 8, .001);
        a.sclk = f.w(64, 1);
        a.mclk = f.w(68, 1);
        a.coreClk = f.list(88, 8, 1);
        uint32_t t = u32(r, 108);
        if (content == 1 && t != 0xffffffff) {
            a.power = t & 0x0f;
            a.heat = t & 0x70;
        } else if (content >= 2 && r.size() >= 128) {   // from v2.2 on there is a status that means the same on every chip
            uint32_t power = u32(r, 120), heat = u32(r, 124);
            if (power != 0xffffffff || heat != 0xffffffff) {
                a.power = power & 0xff;
                a.heat = heat != 0;
            }
        }
    } else if (format == 3 && content == 0 && r.size() == 264) {
        a.tempGfx = f.w(4, .01);
        a.tempSoc = f.w(6, .01);
        a.coreT = f.list(8, 16, .01);
        a.socket = f.d(112, .001);
        a.gfx = f.d(124, .001);
        a.allCores = f.d(132, .001);
        a.coreW = f.list(136, 16, .001);
        a.sclk = f.w(174, 1);
        a.mclk = f.w(186, 1);
        a.coreClk = f.list(190, 16, 1);
        a.cpu = a.allCores;
    } else return false;
    a.ok = a.socket > 0;
    return a.ok;
}

PowerMeter::~PowerMeter() {
    for (auto& r : rapl) close(r.fd);
}

void PowerMeter::open_rapl(bool amdCpu) {
    bool present = false;
    for (auto& e : list_dir("/sys/class/powercap")) {
        if (!starts(e, "intel-rapl:")) continue;
        string p = "/sys/class/powercap/" + e + "/", name = read_text(p + "name");
        // On AMD the "core" domain is the energy of a single core, so only the package is used there.
        if (starts(name, "psys") || (amdCpu && !starts(name, "package"))) continue;
        present = true;
        int fd = open((g_root + p + "energy_uj").c_str(), O_RDONLY | O_CLOEXEC);
        if (fd >= 0) rapl.push_back({fd, name, read_num(p + "max_energy_range_uj", 0)});
    }
    raplBlocked = present && rapl.empty();
}

void PowerMeter::init(const string& gpuMetrics, const string& hwmonWatts) {
    Apu probe;
    if (!gpuMetrics.empty() && parse_gpu_metrics(slurp(gpuMetrics, 4096), probe)) {
        metrics = gpuMetrics;
        metricsHw = hwmonWatts;
        return;
    }
    if (!rapl.empty()) return;
    for (auto& h : list_dir("/sys/class/hwmon")) {
        string p = "/sys/class/hwmon/" + h + "/", name = read_text(p + "name");
        if (name != "zenpower") continue;
        for (auto& f : list_dir(p)) {
            if (!starts(f, "power") || !ends(f, "_input")) continue;
            string label = read_text(p + f.substr(0, f.find('_')) + "_label");
            if (label.find("Core") != string::npos) hwmon.push_back({p + f, Part::Cpu});
            else if (label.find("SoC") != string::npos) hwmon.push_back({p + f, Part::Soc});
        }
    }
}

void PowerMeter::tick() {
    if (metrics.empty()) return;
    Apu a;
    if (!parse_gpu_metrics(slurp(metrics, 4096), a)) return;
    if (!unitChecked && !metricsHw.empty()) {
        // Some old firmware reports watts instead of milliwatts. The hwmon reading of the same sensor settles it.
        double hw = read_num(metricsHw) / 1e6;
        if (hw > 1) {
            unitChecked = true;
            if (std::abs(a.socket * 1000 - hw) < std::abs(a.socket - hw)) unit = 1000;
        }
    }
    if (!n) {
        sum = a;
        slots.resize(a.coreClk.size());
    } else {
        for (double Apu::*m : {&Apu::socket, &Apu::cpu, &Apu::soc, &Apu::gfx, &Apu::act, &Apu::sclk, &Apu::mclk, &Apu::tempGfx, &Apu::tempSoc})
            sum.*m += a.*m;
        for (size_t i = 0; i < a.coreW.size() && i < sum.coreW.size(); i++) {
            sum.coreW[i] += a.coreW[i];
            sum.coreT[i] += a.coreT[i];
        }
        sum.heat |= a.heat;
        sum.power |= a.power;
    }
    for (size_t i = 0; i < a.coreClk.size() && i < slots.size(); i++)
        if (a.coreClk[i] > 0) slots[i] = true;      // disabled cores keep an empty slot in the table
    n++;
}

void PowerMeter::from_apu(Data& d) {
    Apu a = sum;
    double k = 1.0 / n;
    n = 0;
    auto watts = [&](double v) { return v < 0 ? -1 : v * k * unit; };
    double socket = watts(a.socket), cpu = watts(a.cpu), soc = watts(a.soc), gfx = watts(a.gfx), cores = 0;
    bool perCore = false;
    for (double w : a.coreW)
        if (w > 0) {
            cores += watts(w);
            perCore = true;
        }
    std::vector<size_t> used;
    for (size_t i = 0; i < slots.size(); i++)
        if (slots[i]) used.push_back(i);
    if (perCore && used.size() == d.cores.size())
        for (size_t i = 0; i < used.size(); i++) {
            d.cores[i].watts = std::max(0.0, watts(a.coreW[used[i]]));
            if (a.coreT[used[i]] > 0) d.cores[i].temp = a.coreT[used[i]] * k;
        }

    double gpu = -1;
    bool estimated = false, combined = false;
    if (cpu >= 0) gpu = gfx;                    // separate rails: nothing to work out
    else if (gfx >= 0 && perCore) {
        // On these chips the "gfx" figure is the rail that feeds the cores and the GPU, so the GPU is what the cores
        // do not use. If it ever reads clearly below the cores, it was not that rail.
        if (gfx < cores * .85 && cores > 5) separateGfx = true;
        cpu = cores;
        gpu = separateGfx ? gfx : std::max(0.0, gfx - cores);
        estimated = !separateGfx;
    } else if (gfx >= 0) {
        cpu = gfx;
        combined = true;
    } else if (perCore) cpu = cores;

    d.source = "gpu_metrics";
    d.limited = a.heat ? "heat" : a.power ? "power" : "";
    tempSoc = a.tempSoc > 0 ? a.tempSoc * k : -1;
    double left = socket;
    auto part = [&](Part::Kind kind, const char* label, double w, bool est = false) {
        w = std::clamp(w, 0.0, std::max(0.0, left));
        left -= w;
        d.parts.push_back({kind, label, w, est});
        return w;
    };
    if (cpu >= 0) d.wCpu = part(Part::Cpu, combined ? "CPU+GPU" : "CPU", cpu);
    if (gpu >= 0) gpu = part(Part::Gpu, "GPU", gpu, estimated);
    if (soc >= 0) part(Part::Soc, "SoC", soc);
    part(Part::Rest, d.parts.empty() ? "chip" : "other", left);
    for (auto& g : d.gpus)
        if (g.integrated && g.vendor == "amd") {
            g.watts = gpu;
            if (a.act >= 0) g.pct = std::min(100.0, a.act * k);
            if (a.sclk > 0) g.sclk = a.sclk * k;
            if (a.mclk > 0) g.mclk = a.mclk * k;
        }
}

bool PowerMeter::from_rapl(Data& d) {
    double now = mono_now(), dt = raplAt > 0 ? now - raplAt : 0, pkg = 0, core = -1, uncore = -1, dram = -1;
    raplAt = now;
    for (auto& r : rapl) {
        char b[32] = "";
        if (pread(r.fd, b, sizeof b - 1, 0) <= 0) continue;
        double uj = strtod(b, nullptr), used = 0;
        if (r.last >= 0) used = uj >= r.last ? uj - r.last : uj + r.wrap - r.last;
        bool ready = r.last >= 0 && dt > 0;
        r.last = uj;
        if (!ready) continue;
        double w = used / 1e6 / dt;
        if (starts(r.name, "package")) pkg += w;
        else if (r.name == "core") core = std::max(0.0, core) + w;
        else if (r.name == "uncore") uncore = std::max(0.0, uncore) + w;
        else if (r.name == "dram") dram = std::max(0.0, dram) + w;
    }
    d.source = "RAPL";
    if (core > 0) {
        d.wCpu = std::min(core, pkg);
        d.parts.push_back({Part::Cpu, "CPU", d.wCpu});
        double gpu = uncore > 0 ? std::min(uncore, pkg - d.wCpu) : 0;
        if (uncore >= 0) d.parts.push_back({Part::Gpu, "GPU", gpu});
        d.parts.push_back({Part::Rest, "other", std::max(0.0, pkg - d.wCpu - gpu)});
        for (auto& g : d.gpus)
            if (g.integrated && uncore >= 0) g.watts = gpu;
    } else {
        d.wCpu = pkg;
        d.parts.push_back({Part::Cpu, "CPU", pkg});
    }
    if (dram >= 0) d.parts.push_back({Part::Soc, "RAM", dram});
    return true;
}

bool PowerMeter::from_hwmon(Data& d) {
    for (auto& [path, kind] : hwmon) {
        double w = std::max(0.0, read_num(path, 0) / 1e6);
        if (kind == Part::Cpu) d.wCpu = std::max(0.0, d.wCpu) + w;
        d.parts.push_back({kind, kind == Part::Cpu ? "CPU" : "SoC", w});
    }
    d.source = "zenpower";
    return true;
}

void PowerMeter::sample(Data& d, double) {
    d.parts.clear();
    d.wCpu = -1;
    d.source = d.powerHint = d.limited = "";
    if (!metrics.empty()) {
        if (!n) tick();
        if (n) from_apu(d);
    } else if (!rapl.empty()) from_rapl(d);
    else if (!hwmon.empty()) from_hwmon(d);
    else d.powerHint = raplBlocked ? "locked" : "none";
}
