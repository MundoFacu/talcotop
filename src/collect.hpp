// Takes one sample of the whole machine and splits the measured watts among processes and services.
#pragma once
#include "gpu.hpp"
#include "power.hpp"
#include "sensors.hpp"
#include <array>
#include <condition_variable>
#include <mutex>
#include <memory>
#include <thread>

class Collector {
public:
    Data d;
    Collector();
    ~Collector();
    void tick() { power.tick(); }
    void sample();
private:
    PowerMeter power;
    GpuReader gpu;
    Sensors sensors;
    double prev = 0, idleWatts = -1;
    unsigned gen = 0;
    long hz, page;
    std::vector<std::array<uint64_t, 8>> prevCpu;
    std::unordered_map<string, uint64_t> cgroupUsec;
    std::unordered_map<unsigned, string> users;
    std::vector<string> batteries;
    std::map<string, string> guests;    // "LXC 101" -> "LXC 101 web"

    // Anything that can hang (network mounts, container sockets) lives in its own thread.
    struct Shared {
        std::mutex m;
        std::condition_variable cv;
        bool stop = false, wantNames = true, done = false;
        std::vector<Mount> mounts;
        std::map<string, string> containers;
        double beat = 0;
    };
    std::shared_ptr<Shared> sh = std::make_shared<Shared>();
    std::thread worker;
    static void work(std::shared_ptr<Shared> sh);

    void discover();
    void cpu();
    void memory();
    void battery();
    void disks(double dt);
    void nets(double dt);
    void processes(double dt);
    void gpu_use(Proc& p, const string& dir, double dt);
    void attribute(double dt);
    void learn_guest(const Proc& p);
};

string group_name(const string& cgroup, const std::map<string, string>& containers, string* kind);
