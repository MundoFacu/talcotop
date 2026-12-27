// Where the CPU watts come from. Tried in this order:
//   1. gpu_metrics, the table the firmware of AMD APUs publishes through amdgpu (no root needed)
//   2. RAPL, on Intel and AMD (most distributions let only root read it)
//   3. the zenpower and amd_energy hwmon drivers
#pragma once
#include "data.hpp"
#include <array>

struct Apu {
    bool ok = false;
    double socket = 0, cpu = -1, soc = -1, gfx = -1, allCores = -1;     // W; -1 when the chip does not fill it in
    double tempGfx = -1, tempSoc = -1, act = -1, sclk = -1, mclk = -1;
    std::vector<double> coreW, coreT, coreClk;
    bool power = false, heat = false;       // limits in force
};
// Accepts v2.1 to v2.4 and v3.0. Any other version or size is refused rather than guessed.
bool parse_gpu_metrics(const string& raw, Apu& a);

class PowerMeter {
public:
    ~PowerMeter();
    // Opens the energy counters. They can stay open after the extra permission is given up.
    void open_rapl(bool amdCpu);
    // gpuMetrics: path of the table of the integrated GPU; hwmonWatts: its PPT reading, used to check the unit.
    void init(const string& gpuMetrics, const string& hwmonWatts);
    void tick();                        // cheap, called several times per sample; the readings are averaged
    void sample(Data& d, double dt);    // fills source, parts, wCpu, cores[] and the integrated GPU
    double tempSoc = -1;
private:
    struct Domain { int fd; string name; double wrap, last = -1; };
    string metrics, metricsHw;
    std::vector<Domain> rapl;
    std::vector<std::pair<string, Part::Kind>> hwmon;
    bool raplBlocked = false, separateGfx = false, unitChecked = false;
    double unit = 1, raplAt = 0;
    std::vector<bool> slots;
    Apu sum;
    int n = 0;
    void from_apu(Data& d);
    bool from_rapl(Data& d);
    bool from_hwmon(Data& d);
};
