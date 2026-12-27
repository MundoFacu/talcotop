// A made-up machine, for screenshots and for looking around: `talcotop --demo`.
#pragma once
#include "data.hpp"
class Demo {
public:
    Data d;
    Demo();
    void sample(double dt);
private:
    double t = 0;
};
