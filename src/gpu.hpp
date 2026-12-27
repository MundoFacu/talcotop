// GPUs: amdgpu through sysfs, NVIDIA through NVML (loaded at run time, never linked), Intel through sysfs and fdinfo.
#pragma once
#include "data.hpp"

class GpuReader {
public:
    ~GpuReader();
    void init(Data& d);
    void sample(Data& d, double dt);
    int index_of(const string& pdev) const;         // which GPU a DRM client belongs to, -1 if unknown
    // NVIDIA does not fill in fdinfo; its driver reports usage per process.
    struct NvProc { int gpu = 0; double pct = 0; uint64_t vram = 0; };
    std::multimap<int, NvProc> nvProcs;
    string apuMetrics, apuWatts;
private:
    struct Dev { string vendor, dev, hwmon, card; int nv = -1; double lastEnergy = -1; };
    std::vector<Dev> devs;
    std::map<string, int> byPci;
    void* nvml = nullptr;
    unsigned long long nvSince = 0;
    void init_nvidia(Data& d);
    void sample_nvidia(Data& d);
    template <class F> F sym(const char* name) const;
};
