// Temperatures and fans from every hwmon driver: board chips (nct6775, it87, asus_ec...), laptops (thinkpad, dell_smm), disks, RAM.
#pragma once
#include "data.hpp"

class Sensors {
public:
    void init(Data& d);
    void sample(Data& d, double tempSoc);
private:
    struct T { string path; Temp t; int rank; double top = 125; };     // top: above this it is not a real reading
    std::vector<T> temps;
    std::vector<std::pair<string, int>> coreTemps;  // coretemp: one reading per core
    string cpu;
    struct F { string rpm, pwm; };
    std::vector<F> fanFiles;
    string fanJson;
    void read_fan_json(Data& d);
};
