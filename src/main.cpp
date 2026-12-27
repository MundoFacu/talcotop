#include "collect.hpp"
#include "demo.hpp"
#include "lang.hpp"
#include "ui.hpp"
#include <algorithm>
#include <clocale>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <poll.h>
#include <unistd.h>

#ifndef VERSION
#define VERSION "dev"
#endif

static const char HELP[] = R"(talcotop )" VERSION R"( - what your Linux machine is doing, and how many watts each thing takes

  talcotop               open the monitor (press h for the keys)
  talcotop --ms 1000     time between updates, in milliseconds
  talcotop --json        print one sample as JSON and quit
  talcotop --demo        a made-up machine, to look around
  talcotop --lang es     interface language: en, es
  talcotop --256         256 colors, for older terminals
  talcotop --truecolor   24-bit color
  talcotop --defaults    ignore the saved settings

For tests: --dump WIDTHxHEIGHT [--ansi] [--samples N] [--keys KEYS]
)";

static volatile sig_atomic_t gResize = 0, gStop = 0;

static string quoted(const string& s) {
    string o = "\"";
    for (unsigned char ch : s) {
        char b[8];
        if (ch == '"' || ch == '\\') { o += '\\'; o += (char)ch; }
        else if (ch < 32) { snprintf(b, sizeof b, "\\u%04x", ch); o += b; }
        else o += (char)ch;
    }
    return o + "\"";
}

// Readings the machine does not have come out as null.
struct Json {
    string s;
    bool first = true;
    void sep() { if (!first) s += ","; first = false; }
    void key(const char* k) { sep(); if (k) s += quoted(k) + ":"; }
    void open(const char* k, char c) { key(k); s += c; first = true; }
    void close(char c) { s += c; first = false; }
    void put(const char* k, const string& v) { key(k); s += quoted(v); }
    void put(const char* k, const char* v) { put(k, string(v)); }
    void put(const char* k, bool v) { key(k); s += v ? "true" : "false"; }
    void put(const char* k, uint64_t v) { key(k); s += std::to_string(v); }
    void put(const char* k, int v) { key(k); s += std::to_string(v); }
    void put(const char* k, double v, bool known = true) {
        char b[48];
        snprintf(b, sizeof b, "%.3f", v);
        key(k);
        s += known && std::isfinite(v) ? b : "null";
    }
    void opt(const char* k, double v) { put(k, v, v >= 0); }
};

static string json(const Data& d) {
    Json j;
    bool power = !d.source.empty();
    j.open(nullptr, '{');
    j.put("version", VERSION);
    j.put("host", d.host);
    j.put("cpu", d.cpuName);
    j.put("cpu_pct", d.cpu);
    j.opt("cpu_temp_c", d.cpuTemp);
    j.put("mem_total", d.memTotal);
    j.put("mem_used", d.memUsed);
    j.put("swap_used", d.swapUsed);
    j.open("power", '{');
    j.put("source", d.source);
    j.put("total_w", d.wTotal, power);
    j.put("unassigned_w", d.wUnassigned, power);
    j.open("parts", '[');
    for (auto& p : d.parts) {
        j.open(nullptr, '{');
        j.put("name", p.label);
        j.put("watts", p.watts);
        j.put("estimated", p.estimated);
        j.close('}');
    }
    j.close(']');
    j.close('}');
    j.open("cores", '[');
    for (auto& c : d.cores) {
        j.open(nullptr, '{');
        j.opt("watts", c.watts);
        j.opt("temp_c", c.temp);
        j.close('}');
    }
    j.close(']');
    j.open("gpus", '[');
    for (auto& g : d.gpus) {
        j.open(nullptr, '{');
        j.put("name", g.name);
        j.put("vendor", g.vendor);
        j.put("integrated", g.integrated);
        j.put("asleep", g.asleep);
        j.put("pct", g.pct);
        j.opt("temp_c", g.temp);
        j.opt("watts", g.watts);
        j.opt("mhz", g.sclk);
        j.opt("fan_pct", g.fan);
        j.put("vram_used", g.vramUsed);
        j.put("vram_total", g.vramTotal);
        j.close('}');
    }
    j.close(']');
    j.open("fans", '[');
    for (auto& f : d.fans) {
        j.open(nullptr, '{');
        j.put("name", f.name);
        j.opt("rpm", f.rpm);
        j.opt("pct", f.pct);
        j.close('}');
    }
    j.close(']');
    j.open("temps", '[');
    for (auto& t : d.temps) {
        j.open(nullptr, '{');
        j.put("name", t.label);
        j.put("c", t.c);
        j.close('}');
    }
    j.close(']');
    j.open("disks", '[');
    for (auto& k : d.disks) {
        j.open(nullptr, '{');
        j.put("name", k.name);
        j.put("read_bps", k.rd);
        j.put("write_bps", k.wr);
        j.put("busy_pct", k.busy);
        j.close('}');
    }
    j.close(']');
    j.open("net", '[');
    for (auto& n : d.nets) {
        j.open(nullptr, '{');
        j.put("name", n.name);
        j.put("rx_bps", n.rx);
        j.put("tx_bps", n.tx);
        j.close('}');
    }
    j.close(']');
    j.open("services", '[');
    for (auto& [k, g] : d.groups) {
        j.open(nullptr, '{');
        j.put("name", g.name);
        j.put("kind", g.kind);
        j.put("procs", g.procs);
        j.put("cpu_thread_pct", g.cpuPct);
        j.put("gpu_pct", g.gpuPct);
        j.put("watts", g.watts, power);
        j.put("mem", g.mem);
        j.close('}');
    }
    j.close(']');
    j.open("processes", '[');
    for (auto& [k, p] : d.procs) {
        if (p.cpuPct < .05 && p.gpuPct < .05) continue;
        j.open(nullptr, '{');
        j.put("pid", k);
        j.put("name", p.comm);
        j.put("user", p.user);
        j.put("cpu_thread_pct", p.cpuPct);
        j.put("gpu_pct", p.gpuPct);
        j.put("watts", p.watts, power);
        j.put("rss", p.rss);
        j.close('}');
    }
    j.close(']');
    j.close('}');
    return j.s;
}

struct Source {
    std::unique_ptr<Collector> real;
    std::unique_ptr<Demo> demo;
    explicit Source(bool fake) {
        if (fake) demo = std::make_unique<Demo>();
        else real = std::make_unique<Collector>();
    }
    const Data& data() const { return demo ? demo->d : real->d; }
    void tick() { if (real) real->tick(); }
    void sample(double dt) {
        if (demo) demo->sample(dt);
        else real->sample();
    }
};

static bool terminal_has_truecolor() {
    auto env = [](const char* k) { const char* v = getenv(k); return string(v ? v : ""); };
    string color = env("COLORTERM"), term = env("TERM"), prog = env("TERM_PROGRAM");
    for (const char* t : {"kitty", "ghostty", "alacritty", "direct", "foot"})
        if (term.find(t) != string::npos) return true;
    return color == "truecolor" || color == "24bit" || prog == "iTerm.app" || prog == "vscode" || prog == "WezTerm" || prog == "ghostty";
}

static int monitor(Config cfg, bool demo, bool truecolor, bool save) {
    Screen s;
    s.truecolor = truecolor;
    struct sigaction sa{};
    sa.sa_handler = [](int) { gResize = 1; };
    sigaction(SIGWINCH, &sa, nullptr);
    sa.sa_handler = [](int) { gStop = 1; };
    for (int g : {SIGTERM, SIGINT, SIGHUP}) sigaction(g, &sa, nullptr);

    Source src(demo);
    Ui u(std::move(cfg));
    u.canKill = !demo && g_root.empty();
    s.enter();
    u.draw(src.data(), s.w, s.h);
    s.flush(u.c);
    string in;
    double nextSample = mono_now() + .5, nextTick = 0;      // the first sample has no rates, so the second one comes soon
    while (!u.quit && !gStop) {
        double wait = std::min(nextSample, nextTick) - mono_now();
        pollfd p{0, POLLIN, 0};
        int r = poll(&p, 1, in.empty() ? std::clamp((int)(wait * 1000) + 1, 1, 1000) : 30);
        bool dirty = false;
        if (r > 0) {
            char b[1024];
            ssize_t n = read(0, b, sizeof b);
            if (n > 0) in.append(b, n);
            else if (p.revents & (POLLHUP | POLLERR)) break;
        }
        if (!in.empty()) {
            int old = u.cfg.ms;
            for (auto& e : parse_input(in, r == 0)) {
                u.event(e, src.data());
                dirty = true;
                if (!u.quit) u.draw(src.data(), s.w, s.h);
            }
            if (u.cfg.ms != old) nextSample = std::min(nextSample, mono_now() + u.cfg.ms / 1000.0);
        }
        if (u.suspend) {
            u.suspend = false;
            s.leave();
            raise(SIGSTOP);
            s.enter();
            dirty = true;
        }
        if (gResize) {
            gResize = 0;
            s.size();
            s.invalidate();
            dirty = true;
        }
        double now = mono_now();
        if (now >= nextTick) {
            if (!u.paused) src.tick();
            nextTick = now + .2;
        }
        if (now >= nextSample) {
            if (!u.paused) src.sample(u.cfg.ms / 1000.0);
            nextSample = now + u.cfg.ms / 1000.0;
            dirty = true;
        }
        if (dirty && !u.quit) {
            u.draw(src.data(), s.w, s.h);
            s.flush(u.c);
        }
    }
    s.leave();
    if (save) u.cfg.save();
    return 0;
}

int main(int argc, char** argv) {
    setlocale(LC_CTYPE, "");
    if (MB_CUR_MAX < 2) setlocale(LC_CTYPE, "C.UTF-8");
    if (const char* root = secure_getenv("TALCOTOP_ROOT")) g_root = root;
    bool asJson = false, dump = false, ansi = false, defaults = false, demo = false;
    int color = -1, ms = 0, W = 0, H = 0, samples = 2;
    string keys, lang;
    for (int i = 1; i < argc; i++) {
        string a = argv[i];
        auto next = [&] { return i + 1 < argc ? string(argv[++i]) : string(); };
        if (a == "--help" || a == "-h") { std::cout << HELP; return 0; }
        if (a == "--version" || a == "-V") { std::cout << "talcotop " VERSION "\n"; return 0; }
        if (a == "--json") asJson = true;
        else if (a == "--demo") demo = true;
        else if (a == "--256") color = 0;
        else if (a == "--truecolor") color = 1;
        else if (a == "--defaults") defaults = true;
        else if (a == "--ansi") ansi = true;
        else if (a == "--lang") lang = next();
        else if (a == "--keys") keys = next();
        else if (a == "--samples") samples = std::max(1, atoi(next().c_str()));
        else if (a == "--ms") ms = std::clamp(atoi(next().c_str()), 250, 10000);
        else if (a == "--dump") {
            dump = true;
            if (sscanf(next().c_str(), "%dx%d", &W, &H) != 2 || W < 1 || H < 1 || W > 1000 || H > 500) {
                std::cerr << "usage: --dump WIDTHxHEIGHT\n";
                return 2;
            }
        } else {
            std::cerr << "talcotop: unknown option " << a << " (try --help)\n";
            return 2;
        }
    }
    Config cfg;
    if (!defaults && !dump) cfg.load();
    if (ms) cfg.ms = ms;
    if (!lang.empty()) cfg.lang = lang;
    set_language(dump && lang.empty() ? "en" : cfg.lang);

    if (asJson || dump) {
        Source src(demo);
        for (int i = 1; i < samples; i++) {
            double secs = ms ? ms / 1000.0 : 1, end = mono_now() + secs;
            while (!demo && mono_now() < end) {
                usleep(100000);
                src.tick();
            }
            src.sample(secs);
        }
        if (asJson) {
            std::cout << json(src.data()) << "\n";
            return 0;
        }
        Ui u(cfg);
        u.canKill = false;
        u.draw(src.data(), W, H);
        for (auto& e : parse_input(keys, true)) {
            u.event(e, src.data());
            u.draw(src.data(), W, H);
        }
        Screen s;
        s.truecolor = color != 0;
        std::cout << (ansi ? s.frame(u.c) : u.c.text());
        return 0;
    }
    if (!isatty(0) || !isatty(1)) {
        std::cerr << "talcotop needs a terminal; for scripts there is --json\n";
        return 1;
    }
    return monitor(cfg, demo, color >= 0 ? color == 1 : terminal_has_truecolor(), !demo);
}
