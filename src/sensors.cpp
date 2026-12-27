#include "sensors.hpp"
#include <algorithm>
#include <cstdlib>

void Sensors::init(Data& d) {
    int ram = 0;
    std::vector<int> coreIds;
    for (auto& t : list_dir("/sys/devices/system/cpu"))
        if (starts(t, "cpu") && t.size() > 3 && isdigit((unsigned char)t[3])) coreIds.push_back((int)read_num("/sys/devices/system/cpu/" + t + "/topology/core_id", 0));
    std::sort(coreIds.begin(), coreIds.end());
    coreIds.erase(std::unique(coreIds.begin(), coreIds.end()), coreIds.end());
    int cpuRank = 99;
    for (auto& h : list_dir("/sys/class/hwmon")) {
        string p = "/sys/class/hwmon/" + h + "/", chip = read_text(p + "name");
        static const std::set<string> cpuChips{"k10temp", "coretemp", "zenpower", "cpu_thermal", "soc_thermal", "cpu", "cpuss0_thermal"};
        bool isCpu = cpuChips.count(chip), gpu = chip == "amdgpu" || chip == "radeon" || chip == "nouveau" || chip == "i915" || chip == "xe";
        for (auto& f : list_dir(p)) {
            if (!ends(f, "_input")) continue;
            string id = f.substr(0, f.size() - 6), label = read_text(p + id + "_label");
            if (starts(id, "fan")) {
                string pwm = "pwm" + id.substr(3);
                d.fans.push_back({!label.empty() ? label : gpu ? "GPU fan" : chip + " " + id});
                fanFiles.push_back({p + f, can_read(p + pwm) ? p + pwm : ""});
            } else if (starts(id, "temp") && !gpu) {
                double crit = read_num(p + id + "_crit") / 1000;
                T t{p + f, {label, 0, 80, 95}, 5};
                // Inputs with nothing connected float, often above 110. Nothing these board chips measure gets that hot.
                for (const char* board : {"nct", "it8", "w83", "f718", "f719"})
                    if (starts(chip, board)) t.top = 105;
                if (isCpu) {
                    if (starts(label, "Core ")) {
                        auto it = std::find(coreIds.begin(), coreIds.end(), atoi(label.c_str() + 5));
                        if (it != coreIds.end()) coreTemps.push_back({p + f, int(it - coreIds.begin())});
                        continue;
                    }
                    // Tdie is the real temperature on the Ryzen models whose Tctl carries an offset.
                    int r = label == "Tdie" ? 0 : label == "Tctl" || starts(label, "Package") ? 1 : id == "temp1" ? 2 : 9;
                    if (r < cpuRank) { cpuRank = r; cpu = p + f; }
                    continue;
                }
                if (chip == "nvme") {
                    if (id != "temp1") continue;
                    string dev = base_name(real_path(p + "device"));
                    t.t = {starts(dev, "nvme") ? dev : "nvme", 0, 70, 80};
                    t.rank = 2;
                } else if (chip == "drivetemp") {
                    auto b = list_dir(p + "device/block");
                    t.t = {b.empty() ? "disk" : b[0], 0, 50, 60};
                    t.rank = 2;
                } else if (chip == "spd5118" || chip == "jc42") {
                    t.t = {"RAM " + std::to_string(++ram), 0, 70, 85};
                    t.rank = 3;
                } else if (chip == "acpitz" || chip == "pch_cannonlake" || starts(chip, "pch_")) {
                    t.t.label = chip == "acpitz" ? "ACPI" : "chipset";
                    t.rank = 4;
                } else if (starts(chip, "i350")) {
                    t.t.label = "LAN";
                } else if (label.empty()) t.t.label = chip == "iwlwifi_1" || starts(chip, "iwlwifi") || starts(chip, "mt7") ? "Wi-Fi" : chip;
                if (crit > 40 && crit < 130 && t.rank > 2) { t.t.crit = crit; t.t.warn = crit - 15; }
                temps.push_back(t);
            }
        }
    }
    if (cpu.empty())
        for (auto& z : list_dir("/sys/class/thermal")) {
            string p = "/sys/class/thermal/" + z + "/", type = read_text(p + "type");
            if (type == "x86_pkg_temp" || type.find("cpu") != string::npos) { cpu = p + "temp"; break; }
        }
    std::stable_sort(temps.begin(), temps.end(), [](auto& a, auto& b) { return a.rank < b.rank; });
    // Boards whose fans the kernel cannot see can publish them in /run/<anything with "fan">/fans.json.
    for (auto& e : list_dir("/run"))
        if (e.find("fan") != string::npos && can_read("/run/" + e + "/fans.json")) fanJson = "/run/" + e + "/fans.json";
}

void Sensors::read_fan_json(Data& d) {
    string s = slurp(fanJson, 4096);
    auto get = [&](const string& k) {
        size_t p = s.find("\"" + k + "\":");
        return p == string::npos ? -1.0 : strtod(s.c_str() + p + k.size() + 3, nullptr);
    };
    bool fresh = wall_now() - get("ts") < 30;
    d.fanNote = fresh ? "" : "stale";
    size_t base = fanFiles.size();
    for (int i = 1; i <= 8; i++) {
        string k = "fan" + std::to_string(i);
        double rpm = get(k + "_rpm"), pct = get(k + "_pct");
        if (rpm < 0 && pct < 0 && d.fans.size() < base + i) break;
        if (d.fans.size() < base + i) d.fans.push_back({"fan " + std::to_string(i)});
        d.fans[base + i - 1].rpm = fresh ? rpm : -1;
        d.fans[base + i - 1].pct = fresh ? pct : -1;
        d.fans[base + i - 1].spun = true;
    }
}

void Sensors::sample(Data& d, double tempSoc) {
    d.cpuTemp = cpu.empty() ? -1 : read_num(cpu, -1000) / 1000;
    if (d.cpuTemp > 0) d.hTemp.add(d.cpuTemp);
    for (auto& [path, core] : coreTemps)
        if (core < (int)d.cores.size()) d.cores[core].temp = read_num(path, -1000) / 1000;

    d.temps.clear();
    if (d.cpuTemp > 0) d.temps.push_back({"CPU", d.cpuTemp, 85, 95});
    for (size_t i = 0; i < d.gpus.size(); i++)
        if (d.gpus[i].temp > 0 && !d.gpus[i].asleep) d.temps.push_back({d.gpus.size() > 1 ? "GPU " + std::to_string(i + 1) : "GPU", d.gpus[i].temp, 80, 95});
    if (tempSoc > 0) d.temps.push_back({"SoC", tempSoc, 80, 95});
    for (auto& t : temps) {
        double c = read_num(t.path, -1000) / 1000;
        if (c < 5 || c > t.top) continue;     // unconnected board sensors read 0, -62, 127...
        Temp x = t.t;
        x.c = c;
        d.temps.push_back(x);
    }

    for (size_t i = 0; i < fanFiles.size(); i++) {
        Fan& f = d.fans[i];
        f.rpm = read_num(fanFiles[i].rpm);
        double pwm = fanFiles[i].pwm.empty() ? -1 : read_num(fanFiles[i].pwm);
        f.pct = pwm >= 0 ? pwm / 2.55 : -1;
        f.spun |= f.rpm > 0;
    }
    if (!fanJson.empty()) read_fan_json(d);
}
