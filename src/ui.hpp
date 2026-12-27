#pragma once
#include "data.hpp"
#include "term.hpp"
#include <functional>

struct Theme {
    string name;
    RGB bg, fg, dim, faint, title, sel, line;
    RGB cpuBox, gpuBox, powBox, senBox, memBox, dskBox, netBox, lstBox;
    Grad cpu, gpu, pow, temp, mem, fan;
    RGB rx, tx, part[4];        // part: CPU, GPU, SoC, rest
};

struct Config {
    int ms = 2000, boxes = 0xff;
    string sort = "watts", theme = "talc", lang;
    bool reverse = false, tree = false, perThread = false, services = true, kernel = false;
    void load();
    void save() const;
    static string path();
};
enum Box { CPU = 1, ENERGY = 2, GPU = 4, SENSORS = 8, MEMORY = 16, DISKS = 32, NETWORK = 64, LIST = 128 };

class Ui {
public:
    Config cfg;
    Canvas c;
    bool quit = false, paused = false, suspend = false;
    bool canKill = true;
    explicit Ui(Config k) : cfg(std::move(k)) {}
    void draw(const Data& d, int w, int h);
    void event(const Event& e, const Data& d);
private:
    struct Rect { int x, y, w, h; };
    struct Hit { Rect r; std::function<void()> run; };
    struct Row {
        int pid = 0;
        string prefix;
        const Proc* p = nullptr;
        const Group* g = nullptr;
        double cpu = 0, gpu = 0, watts = 0, wh = 0;
        uint64_t mem = 0;
        const string& name() const { return g ? g->name : p->comm; }
    };
    struct Column { string id, head; int w; };
    enum Modal { None, Help, Signals, Confirm } modal = None;

    const Theme* t = nullptr;
    std::vector<Hit> hits;
    std::vector<Row> rows;
    int sel = 0, top = 0, page = 10, netIndex = 0, gpuIndex = 0;
    int selPid = 0;
    string selGroup, filter, onlyGroup, hidden;
    std::set<string> onlyCgroups;
    std::set<int> folded;
    bool typing = false, details = false;
    int sig = 15, sigSel = 0, target = 0;
    uint64_t targetStart = 0;
    string targetName, toast;
    double toastAt = 0;

    void key(const string& k, const Data& d);
    void move(int by);
    void ask(int s, const Data& d);
    void fire(const Data& d);
    void build(const Data& d);
    void build_tree();
    bool selected() const { return cfg.services ? !selGroup.empty() : selPid != 0; }
    bool matches(const Row& r) const;

    void click(Rect r, std::function<void()> f) { hits.push_back({r, std::move(f)}); }
    void frame(Rect r, RGB color, const string& key, const string& title, const string& right = "");
    void graph(Rect r, const Hist& v, double max, const Grad& g, bool down = false, const RGB* solid = nullptr);
    void meter(int x, int y, int w, double pct, const Grad& g);
    void pair(int x, int y, int w, const string& k, const string& v, RGB color);

    void header(const Data& d);
    void footer(const Data& d);
    void cpu(const Data& d, Rect r);
    void energy(const Data& d, Rect r);
    void gpu(const Data& d, Rect r);
    void sensors(const Data& d, Rect r);
    void memory(const Data& d, Rect r);
    void disks(const Data& d, Rect r);
    void network(const Data& d, Rect r);
    void list(const Data& d, Rect r);
    int detail(const Data& d, Rect r);
    void row(const Data& d, const Row& q, int y, int x, int leftW, int graphW, const std::vector<Column>& cols, double wattsMax);
    void overlay();
};
