#include "ui.hpp"
#include "lang.hpp"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <time.h>
#include <unistd.h>

static const std::vector<Theme> THEMES = {
    {"talc", {13, 15, 20}, {220, 224, 232}, {138, 146, 162}, {58, 64, 78}, {245, 247, 250}, {40, 48, 66}, {58, 64, 78},
     {86, 156, 120}, {150, 110, 200}, {214, 146, 62}, {90, 140, 190}, {170, 150, 70}, {120, 130, 170}, {120, 90, 160}, {170, 84, 92},
     {{80, 200, 140}, {232, 200, 90}, {240, 84, 84}}, {{96, 170, 240}, {160, 120, 240}, {240, 100, 200}},
     {{250, 210, 110}, {245, 150, 60}, {240, 74, 74}}, {{90, 170, 230}, {235, 190, 90}, {240, 74, 74}},
     {{110, 200, 170}, {210, 200, 100}, {240, 110, 90}}, {{110, 200, 220}, {130, 170, 240}, {220, 130, 220}},
     {110, 190, 240}, {240, 130, 170}, {{90, 205, 145}, {165, 125, 245}, {240, 180, 80}, {120, 130, 150}}},
    {"night", {0, 0, 0}, {204, 204, 204}, {140, 140, 140}, {64, 64, 64}, {238, 238, 238}, {70, 30, 34}, {64, 64, 64},
     {61, 123, 70}, {61, 123, 120}, {150, 120, 50}, {90, 110, 150}, {138, 136, 46}, {110, 110, 110}, {66, 62, 140}, {146, 53, 53},
     {{119, 202, 155}, {203, 192, 108}, {220, 76, 76}}, {{119, 202, 202}, {150, 150, 230}, {220, 76, 200}},
     {{240, 220, 120}, {240, 160, 70}, {220, 76, 76}}, {{70, 134, 200}, {190, 110, 200}, {240, 64, 120}},
     {{146, 200, 90}, {220, 200, 80}, {220, 90, 70}}, {{116, 190, 220}, {130, 150, 230}, {200, 120, 220}},
     {120, 140, 240}, {220, 110, 200}, {{119, 202, 155}, {150, 120, 230}, {235, 190, 80}, {130, 130, 130}}},
    {"light", {250, 250, 247}, {36, 40, 48}, {96, 102, 114}, {200, 203, 210}, {10, 12, 16}, {214, 226, 244}, {190, 194, 202},
     {40, 130, 80}, {120, 70, 180}, {180, 100, 10}, {40, 100, 160}, {130, 110, 10}, {80, 90, 130}, {90, 60, 140}, {160, 50, 60},
     {{20, 140, 80}, {180, 130, 0}, {200, 40, 40}}, {{30, 110, 190}, {110, 70, 200}, {180, 40, 140}},
     {{190, 130, 0}, {200, 90, 10}, {200, 40, 40}}, {{30, 110, 180}, {180, 120, 0}, {200, 40, 40}},
     {{20, 130, 110}, {150, 130, 0}, {200, 70, 40}}, {{20, 130, 150}, {60, 90, 190}, {150, 60, 160}},
     {30, 110, 190}, {190, 50, 110}, {{20, 140, 80}, {110, 70, 200}, {190, 120, 0}, {120, 126, 138}}},
};

static const std::vector<string> SORTS{"watts", "cpu", "gpu", "mem", "wh", "name", "pid", "user", "threads"};
struct Sig { int n; const char *name, *what; };
static const std::vector<Sig> SIGS{
    {SIGTERM, "TERM", "finish cleanly"}, {SIGKILL, "KILL", "kill now"}, {SIGINT, "INT", "like ctrl-c"},
    {SIGHUP, "HUP", "reload or hang up"}, {SIGSTOP, "STOP", "freeze"}, {SIGCONT, "CONT", "continue"},
    {SIGUSR1, "USR1", ""}, {SIGUSR2, "USR2", ""}, {SIGQUIT, "QUIT", "quit with a core dump"}};

// ---- numbers

static string num(double v, int dec = 1) {
    char b[48];
    snprintf(b, sizeof b, "%.*f", dec, v);
    return b;
}
static string bytes(double b, bool rate = false) {
    const char* u[] = {"B", "K", "M", "G", "T", "P"};
    int i = 0;
    while (b >= 1000 && i < 5) { b /= 1024; i++; }
    return num(b, i == 0 || b >= 99.95 ? 0 : 1) + u[i] + (rate ? "/s" : "");
}
static string span(double s) {
    long v = (long)s;
    char b[48];
    if (v >= 86400) snprintf(b, sizeof b, "%ldd %ldh", v / 86400, v / 3600 % 24);
    else if (v >= 3600) snprintf(b, sizeof b, "%ldh %02ldm", v / 3600, v / 60 % 60);
    else snprintf(b, sizeof b, "%ldm %02lds", v / 60, v % 60);
    return b;
}
static string watts(double w) { return w >= 0.05 ? num(w) + " W" : "·"; }
static string wattHours(double w) { return w < 0.0005 ? "·" : num(w, w >= 100 ? 0 : w >= 1 ? 2 : 3); }
static string percent(double p) { return fit(num(p, 0) + "%", 5, true); }
static string lower(string s) {
    for (auto& ch : s) ch = (char)tolower((unsigned char)ch);
    return s;
}

// ---- configuration

string Config::path() {
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    return (x && *x ? string(x) : string(h ? h : ".") + "/.config") + "/talcotop/config";
}
void Config::load() {
    std::ifstream f(path());
    string l;
    while (getline(f, l)) {
        size_t e = l.find('=');
        if (e == string::npos || l[0] == '#') continue;
        string k = l.substr(0, e), v = l.substr(e + 1);
        bool on = v == "1";
        if (k == "update_ms") ms = std::clamp(atoi(v.c_str()), 250, 10000);
        else if (k == "boxes") boxes = (atoi(v.c_str()) & 0xff) ? atoi(v.c_str()) & 0xff : 0xff;
        else if (k == "sort") sort = v;
        else if (k == "theme") theme = v;
        else if (k == "lang") lang = v;
        else if (k == "reverse") reverse = on;
        else if (k == "tree") tree = on;
        else if (k == "per_thread") perThread = on;
        else if (k == "services") services = on;
        else if (k == "kernel_threads") kernel = on;
    }
}
void Config::save() const {
    std::error_code e;
    std::filesystem::create_directories(std::filesystem::path(path()).parent_path(), e);
    string tmp = path() + ".tmp";
    {
        std::ofstream f(tmp);
        f << "# written by talcotop when it quits\nupdate_ms=" << ms << "\nboxes=" << boxes << "\nsort=" << sort << "\ntheme=" << theme
          << "\nlang=" << lang << "\nreverse=" << reverse << "\ntree=" << tree << "\nper_thread=" << perThread
          << "\nservices=" << services << "\nkernel_threads=" << kernel << "\n";
        f.flush();
        if (!f) return;
    }
    std::filesystem::rename(tmp, path(), e);
}

// ---- building blocks

void Ui::frame(Rect r, RGB color, const string& key, const string& title, const string& right) {
    auto [x, y, w, h] = r;
    for (int i = 1; i < w - 1; i++) {
        c.set(x + i, y, U'─', color);
        c.set(x + i, y + h - 1, U'─', color);
    }
    for (int i = 1; i < h - 1; i++) {
        c.set(x, y + i, U'│', color);
        c.set(x + w - 1, y + i, U'│', color);
    }
    c.set(x, y, U'╭', color);
    c.set(x + w - 1, y, U'╮', color);
    c.set(x, y + h - 1, U'╰', color);
    c.set(x + w - 1, y + h - 1, U'╯', color);
    int p = c.put(x + 2, y, " ", color);
    if (!key.empty()) p = c.put(p, y, key + " ", mix(color, t->fg, .45), BOLD);
    p = c.put(p, y, title + " ", t->title, BOLD, std::max(0, x + w - 2 - p));
    int rw = width(right);
    if (rw && p + rw + 4 < x + w) c.put(x + w - rw - 4, y, " " + right + " ", t->dim);
}

// Two samples and four levels per character cell.
void Ui::graph(Rect r, const Hist& v, double max, const Grad& g, bool down, const RGB* solid) {
    static const int L[4] = {0x40, 0x04, 0x02, 0x01}, R[4] = {0x80, 0x20, 0x10, 0x08};
    int need = r.w * 2, n = (int)v.v.size(), levels = r.h * 4;
    if (max <= 0) max = 1;
    auto at = [&](int i) {
        int k = n - need + i;
        return k < 0 ? -1.0 : std::clamp(v.v[k] / max, 0.0, 1.0);
    };
    for (int cx = 0; cx < r.w; cx++)
        for (int cy = 0; cy < r.h; cy++) {
            int bits = 0, line = down ? cy : r.h - 1 - cy;
            for (int s = 0; s < 2; s++) {
                double q = at(cx * 2 + s);
                if (q < 0) continue;
                int dots = std::max(q > 0 || line == 0 ? 1 : 0, (int)std::lround(q * levels)) - line * 4;
                for (int k = 0; k < 4 && k < dots; k++) bits |= (s ? R : L)[down ? 3 - k : k];
            }
            if (!bits) continue;
            double height = r.h == 1 ? std::max(0.0, at(cx * 2 + 1)) : (line + .5) / r.h;
            c.set(r.x + cx, r.y + cy, 0x2800 + bits, solid ? mix(*solid, t->bg, .35 - .35 * (line + 1) / r.h) : g.at(height));
        }
}
void Ui::meter(int x, int y, int w, double pct, const Grad& g) {
    double q = std::clamp(pct / 100, 0.0, 1.0) * w;
    for (int i = 0; i < w; i++) c.set(x + i, y, U'■', i + .5 <= q || (i == 0 && pct > .5) ? g.at((i + .5) / w) : t->faint);
}
void Ui::pair(int x, int y, int w, const string& k, const string& v, RGB color) {
    int vw = width(v);
    c.put(x, y, k, t->dim, 0, std::max(0, w - vw - 1));
    c.put(x + w - vw, y, v, color, BOLD);
}

// ---- first and last line

void Ui::header(const Data& d) {
    time_t now = (time_t)d.now;
    char b[32];
    strftime(b, sizeof b, "%H:%M:%S", localtime(&now));
    c.back(0, 0, c.w, mix(t->bg, t->faint, .35));
    int x = c.put(1, 0, "talcotop", t->pow.b, BOLD);
    x = c.put(x + 1, 0, d.host, t->title, BOLD, 24);
    string speed = "− " + std::to_string(cfg.ms) + " ms +", right = b;
    if (d.batPct >= 0)
        right = string(_("battery")) + " " + num(d.batPct, 0) + "% " + (d.batWatts > .05 ? (d.batCharging ? "▲" : "▼") + num(d.batWatts) + " W  " : " ") + right;
    if (paused) right = string(_("PAUSED")) + "  " + right;
    right += "  " + speed;
    int rx = c.w - width(right) - 1, sx = c.w - 1 - width(speed);
    c.put(rx, 0, right, paused ? t->pow.b : t->fg);
    click({sx - 1, 0, 3, 1}, [this] { cfg.ms = std::max(250, cfg.ms - 250); });
    click({c.w - 4, 0, 4, 1}, [this] { cfg.ms = std::min(10000, cfg.ms + 250); });
    // The short answer, always on top: who is using the most right now.
    const Group* m = nullptr;
    for (auto& [k, g] : d.groups)
        if (!m || std::pair(g.watts, g.cpuPct) > std::pair(m->watts, m->cpuPct)) m = &g;
    string s = string(_("up")) + " " + span(d.uptime);
    if (m && (m->watts >= .5 || m->cpuPct > 10)) {
        s += string("   ") + _("using the most:") + " " + m->name + (m->watts >= .05 ? " " + num(m->watts) + " W" : "") + ", " + num(m->cpuPct / 100) + " " + _("threads");
        if (m->gpuPct > 1) s += ", GPU " + num(m->gpuPct, 0) + "%";
    }
    c.put(x + 2, 0, fit(s, std::max(0, rx - x - 4)), t->dim);
}

void Ui::footer(const Data& d) {
    int y = c.h - 1, x = 1;
    c.back(0, y, c.w, mix(t->bg, t->faint, .35));
    if (d.now - toastAt < 5 && !toast.empty()) {
        c.put(1, y, fit(toast, c.w - 2), t->pow.a, BOLD);
        return;
    }
    auto hint = [&](const string& k, const string& what, const string& send) {
        int w = width(k) + width(what) + 1, x0 = x;
        if (x + w >= c.w) return;
        x = c.put(x, y, k, t->pow.a, BOLD);
        x = c.put(x + 1, y, what, t->fg) + 2;
        click({x0, y, w, 1}, [this, send, &d] { key(send, d); });
    };
    hint("h", _("help"), "h");
    hint("v", _(cfg.services ? "show processes" : "show services"), "v");
    hint("◂▸", _("sort"), "right");
    hint("f", _("filter"), "f");
    if (cfg.services) hint("enter", _("its processes"), "enter");
    else {
        hint("e", _("tree"), "e");
        hint("enter", _("details"), "enter");
        hint("t", _("terminate"), "t");
        hint("s", _("signals"), "s");
    }
    hint("1-8", _("boxes"), "");
    hint("C", _("colors"), "C");
    hint("z", _(paused ? "resume" : "pause"), "z");
    hint("q", _("quit"), "q");
    if (!hidden.empty()) {
        string s = string(_("does not fit:")) + " " + hidden;
        if (x + width(s) + 1 < c.w) c.put(c.w - width(s) - 1, y, s, t->dim);
    }
}

// ---- boxes

void Ui::cpu(const Data& d, Rect r) {
    auto [x, y, w, h] = r;
    frame(r, t->cpuBox, "1", "cpu", d.cpuName);
    int n = (int)d.threads.size(), inner = h - 2, lines = std::max(1, inner - 2);
    // One column per block of threads, as narrow as needed; with many threads only their squares fit.
    int cols = std::max(1, (n + lines - 1) / lines), per = (n + cols - 1) / cols;
    int cw = w >= 150 ? 36 : w >= 118 ? 30 : 20, room = (int)(w * .68), sw;
    while (cw > 12 && cols * cw + 1 > room) cw--;
    bool dense = cols * cw + 1 > room;
    if (dense) {        // 64 threads and up: one coloured cell each
        cw = std::min(room - 2, 66);
        sw = cw + 1;
    } else sw = std::max(cols * cw + 1, std::min(room, 40));
    int gw = w - 3 - sw, sx = x + 2 + gw;
    for (int i = 1; i < h - 1; i++) c.set(sx - 1, y + i, U'│', t->line);
    graph({x + 1, y + 1, gw, inner}, d.hCpu, 100, t->cpu);
    c.put(x + 2, y + 1, " " + num(d.cpu, 0) + "% ", t->cpu.at(d.cpu / 100), BOLD);
    if (gw > 34)
        c.put(x + 9, y + 1, "usr " + num(d.usr, 0) + " " + _("sys") + " " + num(d.sys, 0) + " nice " + num(d.nice, 0) + " " + _("wait") + " " + num(d.iowait, 0) + " ", t->dim);

    double mhz = 0;
    for (auto& a : d.threads) mhz = std::max(mhz, a.mhz);
    int p = sx + 1, end = sx + sw;
    auto say = [&](const string& s, RGB color, uint8_t at = 0) {
        if (p + width(s) <= end) p = c.put(p, y + 1, s, color, at) + 2;
    };
    if (d.cpuTemp > 0) say(num(d.cpuTemp, 0) + "°C", t->temp.at((d.cpuTemp - 35) / 60), BOLD);
    if (mhz > 0) say(num(mhz / 1000, 2) + " GHz", t->fg);
    if (d.wCpu >= 0) say(num(d.wCpu) + " W", t->pow.at(d.wCpu / 60), BOLD);
    if (!d.limited.empty()) say(_(d.limited == "heat" ? "heat limit" : "power limit"), t->cpu.c, BOLD);

    if (dense) {
        for (int i = 0; i < n; i++) {
            int cy = y + 2 + i / (cw - 1);
            if (cy >= y + h - 2) break;
            auto& a = d.threads[i];
            c.set(sx + 1 + i % (cw - 1), cy, U'■', !a.online || a.pct < .5 ? t->faint : t->cpu.at(a.pct / 100));
        }
    } else
        for (int i = 0; i < n; i++) {
            int cx = sx + 1 + (i / per) * cw, cy = y + 2 + i % per;
            if (cy >= y + h - 2) continue;
            auto& a = d.threads[i];
            int idw = n > 100 ? 3 : 2, left = cw - 7 - idw;
            bool showMhz = cw >= 24 && a.mhz > 0, showCore = cw >= 30;
            if (showMhz) left -= 5;
            if (showCore) left -= 6;
            left = std::max(0, left);
            c.put(cx, cy, fit(std::to_string(i), idw, true), t->dim);
            int gx = cx + idw + 1;
            if (!a.online) {
                c.put(gx, cy, "off", t->faint);
                continue;
            }
            for (int q = 0; q < left; q++) c.set(gx + q, cy, U'⣀', t->faint);
            graph({gx, cy, left, 1}, a.h, 100, t->cpu);
            int e = c.put(gx + left, cy, fit(num(a.pct, 0), 4, true) + "%", t->cpu.at(a.pct / 100), a.pct > 60 ? BOLD : 0);
            if (showMhz) e = c.put(e, cy, fit(num(a.mhz / 1000), 4, true) + "G", t->dim);
            auto& core = d.cores[a.core];
            bool first = i == 0 || d.threads[i - 1].core != a.core, last = i + 1 == n || d.threads[i + 1].core != a.core;
            // A core with two threads shows its watts on the first line and its temperature on the second.
            if (showCore && first && core.watts >= 0) c.put(e, cy, fit(num(core.watts), 5, true) + "W", t->pow.at(core.watts / 8));
            else if (showCore && last && core.temp > 0) c.put(e, cy, fit(num(core.temp, 0), 4, true) + "°", t->temp.at((core.temp - 35) / 60));
        }
    string l = string(_("load")) + " " + num(d.load[0], 2) + " " + num(d.load[1], 2) + " " + num(d.load[2], 2);
    if (sw > 52 && d.psiCpu >= 0)
        l += string("   ") + _("pressure") + " cpu " + num(d.psiCpu, 0) + "% " + _("mem") + " " + num(d.psiMem, 0) + "% " + _("disk") + " " + num(d.psiIo, 0) + "%";
    c.put(sx + 1, y + h - 2, fit(l, sw - 1), t->dim);
}

void Ui::energy(const Data& d, Rect r) {
    auto [x, y, w, h] = r;
    int ix = x + 2, iw = w - 4, cy = y + 1, last = y + h - 2;
    bool any = !d.source.empty();
    frame(r, t->powBox, "2", _("energy"), any ? string(_("session")) + " " + wattHours(d.wh) + " Wh" : "");
    if (!any || d.wCpu < 0) {
        if (d.powerHint == "locked") {
            c.put(ix, cy++, fit(_("CPU watts are readable by root only:"), iw), t->pow.b);
            if (cy <= last) c.put(ix, cy++, fit(_("see `sudo make setcap` in the README"), iw), t->fg);
        } else if (!any) c.put(ix, cy++, fit(_("no power readings on this machine"), iw), t->dim);
    }
    if (any && cy <= last) {
        int e = c.put(ix, cy, num(d.wTotal) + " W", t->pow.at(d.wTotal / std::max(60.0, d.wMax)), BOLD);
        string s = string(_("avg")) + " " + num(d.wSecs > 0 ? d.wh * 3600 / d.wSecs : d.wTotal) + "  " + _("max") + " " + num(d.wMax);
        if (iw - (e - ix) > width(s) + 2) c.put(x + w - 2 - width(s), cy, s, t->dim);
        cy++;
        int left = last - cy + 1, gh = std::max(0, left - 2 - std::min(5, std::max(0, left - 3)));
        if (gh > 0) {
            graph({ix, cy, iw, gh}, d.hW, std::max(20.0, d.wMax * 1.05), t->pow);
            cy += gh;
        }
        if (cy <= last) {       // one bar split in slices
            double acc = 0, total = std::max(.1, d.wTotal);
            int px = 0;
            for (auto& p : d.parts) {
                acc += p.watts;
                for (int to = std::min(iw, (int)std::lround(acc / total * iw)); px < to; px++) c.set(ix + px, cy, U'█', t->part[p.kind]);
            }
            cy++;
        }
        if (cy <= last) {
            int px = ix;
            for (auto& p : d.parts) {
                string name = _(p.label), v = (p.estimated ? "~" : "") + num(p.watts);
                if (px + width(name) + width(v) + 3 > x + w - 1) break;
                c.set(px, cy, U'■', t->part[p.kind]);
                px = c.put(px + 2, cy, name + " ", t->dim);
                px = c.put(px, cy, v, t->fg, BOLD) + (iw > 44 ? 3 : 1);
            }
            cy++;
        }
    }
    std::vector<const Group*> g;
    for (auto& [k, v] : d.groups)
        if (v.watts >= .05) g.push_back(&v);
    std::sort(g.begin(), g.end(), [](auto a, auto b) { return a->watts > b->watts; });
    double most = g.empty() ? 1 : std::max(1.0, g[0]->watts);
    int nw = std::min(30, iw / 2), bw = iw - nw - 9;
    for (auto* q : g) {
        if (cy > last) break;
        c.put(ix, cy, fit(q->name, nw), t->fg);
        for (int i = 0; i < bw; i++)
            if (i < std::max(1.0, q->watts / most * bw)) c.set(ix + nw + 1 + i, cy, U'▬', t->pow.at(q->watts / most));
        c.put(ix + iw - 7, cy, fit(watts(q->watts), 7, true), t->pow.at(q->watts / 20), BOLD);
        cy++;
    }
}

void Ui::gpu(const Data& d, Rect r) {
    auto [x, y, w, h] = r;
    int ix = x + 2, iw = w - 4, cy = y + 1, last = y + h - 2, n = (int)d.gpus.size();
    if (!n) {
        frame(r, t->gpuBox, "3", "gpu");
        c.put(ix, cy, fit(_("no GPU with counters"), iw), t->dim);
        return;
    }
    gpuIndex = (gpuIndex % n + n) % n;
    auto& g = d.gpus[gpuIndex];
    frame(r, t->gpuBox, "3", "gpu", n > 1 ? std::to_string(gpuIndex + 1) + "/" + std::to_string(n) + " g▸  " + fit(g.name, std::min(width(g.name), std::max(8, w - 24))) : g.name);
    click({x + w / 2, y, w / 2, 1}, [this] { gpuIndex++; });
    if (g.asleep) {
        c.put(ix, cy, fit(_("powered off to save energy"), iw), t->dim);
        return;
    }
    int e = c.put(ix, cy, (g.partial ? "~" : "") + num(g.pct, 0) + "%", t->gpu.at(g.pct / 100), BOLD) + 2;
    if (g.temp > 0) e = c.put(e, cy, num(g.temp, 0) + "°C", t->temp.at((g.temp - 35) / 60)) + 2;
    if (g.watts >= 0) {
        e = c.put(e, cy, (g.integrated ? "~" : "") + num(g.watts) + " W", t->pow.at(g.watts / (g.limit > 0 ? g.limit : 30)), BOLD);
        string lim = "/" + num(g.limit, 0);
        if (g.limit > 0 && !g.integrated && iw > 34) e = c.put(e, cy, lim, t->dim);
        e += 2;
    }
    string clock = g.sclk >= 0 ? num(g.sclk, 0) + " MHz" : "";
    if (!clock.empty() && e + width(clock) < x + w - 1) c.put(x + w - 2 - width(clock), cy, clock, t->fg);
    cy++;

    std::vector<const Proc*> ps;
    for (auto& [k, p] : d.procs)
        if (!p.gpus.empty() && (p.gpus[gpuIndex] > .5 || (n == 1 && p.vram > (8u << 20)))) ps.push_back(&p);
    auto weight = [&](const Proc* p) { return std::pair(p->gpus[gpuIndex], p->vram); };
    std::sort(ps.begin(), ps.end(), [&](auto a, auto b) { return weight(a) > weight(b); });
    string extra;
    auto add = [&](const string& s) { extra += (extra.empty() ? "" : "  ") + s; };
    if (g.fan >= 0) add(string(_("fan")) + " " + num(g.fan, 0) + "%");
    if (g.video >= 0) add(string(_("video")) + " " + num(g.video, 0) + "%");
    if (g.mclk > 0) add(string(_("mem")) + " " + num(g.mclk, 0) + " MHz");
    if (g.mv > 0) add(num(g.mv / 1000, 2) + " V");
    int fixed = (g.vramTotal > 0) + (g.gttTotal > 0) + !extra.empty();
    int users = std::clamp(h - 5 - fixed, 0, std::min(4, (int)ps.size())), gh = std::max(0, h - 3 - fixed - users);
    if (gh > 0) {
        graph({ix, cy, iw, gh}, g.h, 100, t->gpu);
        cy += gh;
    }
    auto bar = [&](const char* name, uint64_t used, uint64_t total) {
        if (cy > last || !total) return;
        string v = bytes(used) + "/" + bytes(total);
        c.put(ix, cy, name, t->dim);
        meter(ix + 5, cy, iw - 6 - width(v), 100.0 * used / total, t->gpu);
        c.put(x + w - 2 - width(v), cy++, v, t->fg);
    };
    bar("VRAM", g.vramUsed, g.vramTotal);
    bar("GTT", g.gttUsed, g.gttTotal);
    if (!extra.empty() && cy <= last) c.put(ix, cy++, fit(extra, iw), t->dim);
    for (auto* p : ps) {
        if (users-- <= 0 || cy > last) break;
        string v = (p->vram ? bytes(p->vram) : "") + percent(p->gpus[gpuIndex]);
        c.put(ix, cy, fit(p->comm, iw - width(v) - 1), t->fg);
        c.put(x + w - 2 - width(v), cy++, v, t->gpu.at(p->gpus[gpuIndex] / 100));
    }
}

void Ui::sensors(const Data& d, Rect r) {
    auto [x, y, w, h] = r;
    frame(r, t->senBox, "4", _(w < 36 ? "sensors" : "fans and temperatures"));
    int ix = x + 2, iw = w - 4, cy = y + 1, last = y + h - 2;
    std::vector<const Fan*> fans;       // boards list headers with nothing plugged in: show those that ever turned
    for (auto& f : d.fans)
        if (f.spun) fans.push_back(&f);
    if (fans.empty())
        for (auto& f : d.fans)
            if (fans.size() < 2) fans.push_back(&f);
    int nt = (int)d.temps.size(), two = iw >= 30 ? 2 : 1, inner = h - 2;
    int maxFans = std::max(1, std::min((int)fans.size(), inner - std::min(2, (nt + two - 1) / two)));
    if ((int)fans.size() > maxFans) fans.resize(maxFans);
    auto label = [](const Fan* f) { return starts(f->name, "fan ") ? _("fan") + f->name.substr(3) : f->name; };
    int nameW = 0, valueW = 15;
    for (auto* f : fans) nameW = std::max(nameW, std::min(width(label(f)), iw >= 40 ? 16 : 7));
    for (auto* f : fans) {
        if (cy > last) break;
        string v;
        if (f->rpm < 0 && f->pct < 0) v = _("no reading");
        else if (f->rpm < 0) v = f->pct < 1 ? string(_("stopped")) : num(f->pct, 0) + "%  (" + _("no rpm") + ")";
        else v = (f->pct >= 0 ? num(f->pct, 0) + "%  " : "") + (f->rpm < 1 ? string(_("stopped")) : num(f->rpm, 0) + " rpm");
        bool ok = f->rpm >= 0 || f->pct >= 0;
        double level = f->pct >= 0 ? f->pct : f->rpm / 30;
        c.put(ix, cy, fit(label(f), nameW), t->dim);
        int bw = iw - nameW - valueW - 2;
        if (bw > 1) meter(ix + nameW + 1, cy, bw, level, t->fan);
        c.put(ix + iw - valueW, cy, fit(v, valueW, true), ok ? t->fan.at(level / 100) : t->dim, ok ? BOLD : 0);
        cy++;
    }
    if (fans.empty() && inner > 6) c.put(ix, cy++, fit(_("no fans reported"), iw), t->dim);
    if (!d.fanNote.empty() && cy <= last) c.put(ix, cy++, fit(_("old reading: check the fan service"), iw), t->pow.b);
    int lines = (nt + two - 1) / two, gh = last - cy + 1 - lines, cw = iw / two;
    if (gh > 1 && !d.hTemp.v.empty()) {
        graph({ix, cy, iw, gh}, d.hTemp, 100, t->temp);
        cy += gh;
    }
    for (int i = 0; i < nt; i++) {
        int ty = cy + i / two, tx = ix + (i % two) * cw;
        if (ty > last) break;
        auto& a = d.temps[i];
        int lw = std::min(cw - 8, 8), bw = cw - lw - 8;
        c.put(tx, ty, fit(a.label, lw), t->dim);
        if (bw > 1) meter(tx + lw + 1, ty, bw - 1, (a.c - 20) / std::max(1.0, a.crit - 20) * 100, t->temp);
        c.put(tx + cw - 7, ty, fit(num(a.c, 0) + "°C", 6, true), a.c >= a.crit ? t->temp.c : t->temp.at((a.c - 30) / std::max(1.0, a.crit - 30)), a.c >= a.warn ? BOLD : 0);
    }
}

void Ui::memory(const Data& d, Rect r) {
    auto [x, y, w, h] = r;
    frame(r, t->memBox, "5", _("memory"), bytes((double)d.memTotal));
    struct M { const char* name; uint64_t v, total; bool main; };
    std::vector<M> ms{{"used", d.memUsed, d.memTotal, true}, {"available", d.memAvail, d.memTotal, false}, {"cached", d.memCache, d.memTotal, false}, {"free", d.memFree, d.memTotal, false}};
    if (d.swapTotal) ms.push_back({"swap", d.swapUsed, d.swapTotal, true});
    const Grad calm{t->mem.a, t->mem.a, t->mem.a};
    int ix = x + 2, iw = w - 4, cy = y + 1, last = y + h - 2, inner = h - 2;
    bool tall = inner >= 12;
    int gh = std::max(0, inner - (int)ms.size() * (tall ? 2 : 1));
    if (gh > 0) {
        graph({ix, cy, iw, gh}, d.hMem, 100, t->mem);
        cy += gh;
    }
    for (auto& m : ms) {
        if ((inner < 5 && !m.main) || cy > last) continue;
        double p = m.total ? 100.0 * m.v / m.total : 0;
        string v = fit(bytes((double)m.v), 5, true) + percent(p);
        const Grad& g = m.main ? t->mem : calm;
        if (tall) {
            pair(ix, cy++, iw, _(m.name), v, t->fg);
            if (cy <= last) meter(ix, cy++, iw, p, g);
        } else {
            c.put(ix, cy, fit(_(m.name), std::min(11, iw - width(v) - 1)), t->dim);
            int bw = iw - 12 - width(v);
            if (bw > 1) meter(ix + 11, cy, bw, p, g);
            c.put(x + w - 2 - width(v), cy++, v, t->fg);
        }
    }
}

void Ui::disks(const Data& d, Rect r) {
    auto [x, y, w, h] = r;
    frame(r, t->dskBox, "6", _("disks"));
    int ix = x + 2, iw = w - 4, cy = y + 1, last = y + h - 2;
    auto line = [&](const string& name, const string& v, RGB nc, RGB vc, uint8_t at) {
        c.put(ix, cy, fit(name, std::max(0, iw - width(v) - 1)), nc, at);
        c.put(x + w - 2 - width(v), cy++, v, vc);
    };
    for (auto& k : d.disks)
        if (k.whole && cy <= last)
            line(k.name + (k.temp > 0 ? " " + num(k.temp, 0) + "°" : ""), "▼" + bytes(k.rd) + " ▲" + bytes(k.wr) + percent(k.busy), t->title, k.busy > 60 ? t->cpu.c : t->fg, BOLD);
    bool tall = last - cy + 1 >= (int)d.mounts.size() * 2;
    for (auto& m : d.mounts) {
        if (cy > last) break;
        double p = m.total ? 100.0 * m.used / m.total : 0;
        string name = m.path == "/" ? string(_("root")) : base_name(m.path), v;
        if (m.net) name += string(" (") + _("net") + ")";
        if (m.stale) v = _(m.total ? "slow" : "not answering");
        else v = bytes((double)m.avail) + " " + _("free") + percent(p);
        line(name, v, t->fg, p > 90 ? t->cpu.c : t->dim, 0);
        if (tall && cy <= last) meter(ix, cy++, iw, p, t->mem);
    }
}

void Ui::network(const Data& d, Rect r) {
    auto [x, y, w, h] = r;
    int count = (int)d.nets.size();
    if (!count) {
        frame(r, t->netBox, "7", _("network"));
        return;
    }
    netIndex = (netIndex % count + count) % count;
    auto& n = d.nets[netIndex];
    string speed = n.speed <= 0 ? "" : n.speed >= 1000 ? "  " + num(n.speed / 1000.0, n.speed % 1000 ? 1 : 0) + " Gb" : "  " + std::to_string(n.speed) + " Mb";
    frame(r, t->netBox, "7", _("network"), "◂b  " + n.name + "  n▸" + speed);
    click({x + w / 2, y, w / 4, 1}, [this] { netIndex--; });
    click({x + w * 3 / 4, y, w / 4, 1}, [this] { netIndex++; });
    int ix = x + 2, iw = w - 4, inner = h - 2, side = iw >= 44 ? 22 : 0, gw = iw - (side ? side + 1 : 0), above = inner - inner / 2, below = inner / 2;
    auto peak = [&](const Hist& v) {
        double m = 10240;
        for (int i = std::max(0, (int)v.v.size() - gw * 2); i < (int)v.v.size(); i++) m = std::max(m, (double)v.v[i]);
        return m;
    };
    if (above > 0) graph({ix, y + 1, gw, above}, n.hr, peak(n.hr), t->cpu, false, &t->rx);
    if (below > 0) graph({ix, y + 1 + above, gw, below}, n.ht, peak(n.ht), t->cpu, true, &t->tx);
    if (!side) {
        c.put(ix, y + 1, "▼ " + bytes(n.rx, true) + " ", t->rx, BOLD);
        c.put(ix, y + h - 2, "▲ " + bytes(n.tx, true) + " ", t->tx, BOLD);
        return;
    }
    int cy = y + 1;
    auto line = [&](const string& k, const string& v, RGB color) {
        if (cy < y + h - 1) pair(ix + gw + 1, cy++, side, k, v, color);
    };
    for (bool in : {true, false}) {
        line(string(in ? "▼ " : "▲ ") + _(in ? "down" : "up "), bytes(in ? n.rx : n.tx, true), in ? t->rx : t->tx);
        if (inner >= 4) line(string("  ") + _("peak"), bytes(in ? n.topRx : n.topTx, true), t->fg);
        if (inner >= 6) line(string("  ") + _("total"), bytes((double)(in ? n.totalRx : n.totalTx)), t->fg);
    }
    if (inner >= 7) line("ip", !n.up ? _("no link") : n.ip4.empty() ? n.ip6.empty() ? string(_("no ip")) : n.ip6 : n.ip4, t->dim);
}

// ---- list of services or processes

bool Ui::matches(const Row& r) const {
    string f = lower(filter);
    if (r.g) return lower(r.g->name + " " + r.g->kind).find(f) != string::npos;
    if (!onlyGroup.empty()) {
        bool in = onlyGroup == "kernel" ? r.p->kernel : onlyCgroups.empty() ? r.p->comm == onlyGroup : !r.p->kernel && onlyCgroups.count(r.p->cgroup);
        if (!in) return false;
    } else if (r.p->kernel && !cfg.kernel && f.empty()) return false;
    return f.empty() || lower(std::to_string(r.pid) + " " + r.p->user + " " + r.p->comm + " " + r.p->cmd).find(f) != string::npos;
}

void Ui::build(const Data& d) {
    rows.clear();
    auto add = [&](Row r) {
        if (matches(r)) rows.push_back(std::move(r));
    };
    if (cfg.services)
        for (auto& [k, g] : d.groups) add({0, "", nullptr, &g, g.cpuPct, g.gpuPct, g.watts, g.wh, g.mem});
    else
        for (auto& [pid, p] : d.procs) add({pid, "", &p, nullptr, p.cpuPct, p.gpuPct, p.watts, p.wh, p.rss});

    const string& s = cfg.sort;
    auto text = [&](const Row& r) { return lower(s == "user" && r.p ? r.p->user : r.name()); };
    auto value = [&](const Row& r) -> std::pair<double, double> {
        if (s == "cpu") return {r.cpu, r.watts};
        if (s == "gpu") return {r.gpu, (double)(r.g ? r.g->vram : r.p->vram)};
        if (s == "mem") return {(double)r.mem, 0};
        if (s == "wh") return {r.wh, r.watts};
        if (s == "pid") return {-r.pid, 0};
        if (s == "threads") return {r.g ? r.g->procs : r.p->threads, 0};
        return {r.watts, r.cpu};
    };
    bool byText = s == "name" || s == "user";
    std::sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
        if (byText) {
            string A = text(a), B = text(b);
            if (A != B) return cfg.reverse ? A > B : A < B;
        } else {
            auto A = value(a), B = value(b);
            if (A != B) return cfg.reverse ? A < B : A > B;
        }
        return a.name() != b.name() ? a.name() < b.name() : a.pid < b.pid;
    });
    if (!cfg.services && cfg.tree) build_tree();

    // The selection follows the process, not the line.
    bool found = false;
    for (size_t i = 0; i < rows.size() && !found; i++)
        if (cfg.services ? !selGroup.empty() && rows[i].g->name == selGroup : selPid && rows[i].pid == selPid) {
            sel = (int)i;
            found = true;
        }
    sel = std::clamp(sel, 0, std::max(0, (int)rows.size() - 1));
    if (!found) {
        selPid = 0;
        selGroup.clear();
    }
}

void Ui::build_tree() {
    std::set<int> have;
    for (auto& r : rows) have.insert(r.pid);
    std::map<int, std::vector<Row>> kids;
    std::vector<Row> roots, out;
    for (auto& r : rows) (r.p->ppid && have.count(r.p->ppid) ? kids[r.p->ppid] : roots).push_back(r);
    std::function<void(Row, const string&, bool, bool)> walk = [&](Row r, const string& pre, bool lastChild, bool root) {
        auto& k = kids[r.pid];
        bool fold = folded.count(r.pid);
        r.prefix = root ? "" : pre + (lastChild ? "└─ " : "├─ ");
        if (fold && !k.empty()) r.prefix += "[+] ";
        out.push_back(r);
        if (fold) return;
        for (size_t i = 0; i < k.size(); i++) walk(k[i], root ? "" : pre + (lastChild ? "  " : "│ "), i + 1 == k.size(), false);
    };
    for (auto& r : roots) walk(r, "", true, true);
    rows = out;
}

void Ui::move(int by) {
    int n = (int)rows.size();
    if (!n) return;
    if (selected()) sel = (int)std::clamp((long)sel + by, 0L, (long)n - 1);
    else sel = by > 1 ? std::min(top + page, n) - 1 : std::min(top, n - 1);
    if (cfg.services) selGroup = rows[sel].g->name;
    else selPid = rows[sel].pid;
}

int Ui::detail(const Data& d, Rect r) {
    auto& p = d.procs.at(selPid);
    int ix = r.x + 2, iw = r.w - 4, cy = r.y + 1;
    string io = canKill ? slurp("/proc/" + std::to_string(selPid) + "/io", 512) : "", rw;
    if (size_t a = io.find("read_bytes: "); a != string::npos) rw = string("   ") + _("disk: read") + " " + bytes(atof(io.c_str() + a + 12));
    if (size_t a = io.find("\nwrite_bytes: "); a != string::npos) rw += string(", ") + _("written") + " " + bytes(atof(io.c_str() + a + 14));
    const char* st = p.state == 'R' ? "running" : p.state == 'D' ? "waiting for disk" : p.state == 'Z' ? "zombie" : p.state == 'T' || p.state == 't' ? "stopped " : p.state == 'I' ? "idle" : "sleeping";
    auto parent = d.procs.find(p.ppid);
    c.put(ix, cy++, fit(std::to_string(p.pid) + "  " + p.comm + "   " + _(st) + "   " + _("for") + " " + span(std::max(0.0, d.uptime - p.start / (double)sysconf(_SC_CLK_TCK))), iw), t->title, BOLD);
    c.put(ix, cy++, fit(p.cmd, iw), t->fg);
    c.put(ix, cy++, fit("cpu " + num(p.cpuPct) + "% " + _("of one thread") + "   ~" + num(p.watts) + " W   " + wattHours(p.wh) + " Wh   RAM " + bytes((double)p.rss) + (p.vram ? "   VRAM " + bytes((double)p.vram) : "") + rw, iw), t->pow.a);
    c.put(ix, cy++, fit(string(_("user")) + " " + p.user + "   nice " + std::to_string(p.nice) + "   " + _("parent") + " " + std::to_string(p.ppid) + (parent != d.procs.end() ? " " + parent->second.comm : "") + "   " + p.cgroup, iw), t->dim);
    for (int i = 0; i < iw; i++) c.set(ix + i, cy, U'─', t->line);
    return cy + 1;
}

void Ui::row(const Data& d, const Row& q, int y, int x, int leftW, int graphW, const std::vector<Column>& cols, double wattsMax) {
    RGB name = q.cpu + q.gpu < .5 ? t->dim : t->fg;
    uint8_t strong = q.watts > 2 ? BOLD : 0;
    if (q.g) {
        size_t n = q.g->cgroups.size();
        c.put(x, y, fit(q.g->name + (n > 1 ? " ×" + std::to_string(n) : ""), leftW), name, strong);
    } else {
        c.put(x, y, fit(std::to_string(q.pid), 7, true), t->dim);
        int end = x + leftW, a = c.put(x + 8, y, q.prefix, t->faint, 0, leftW - 8);
        string cmd = q.p->cmd;      // without the path of the program
        size_t sp = cmd.find(' '), slash = cmd.rfind('/', sp);
        if (cmd[0] == '/' && slash != string::npos) cmd = cmd.substr(slash + 1);
        int b = c.put(a, y, q.p->comm, name, strong, end - a);
        if (cmd != q.p->comm && end - b > 6) c.put(b + 2, y, fit(cmd, end - b - 2), mix(t->dim, t->bg, .2));
    }
    int cx = x + leftW;
    if (graphW) {
        if (q.g) graph({cx, y, graphW, 1}, q.g->h, std::max(2.0, wattsMax), t->pow);
        else {
            Hist z;
            z.v = q.p->h;
            int w = std::min(graphW, 5);
            graph({cx + graphW - w, y, w, 1}, z, 100, t->cpu);
        }
        cx += graphW + 1;
    }
    for (auto& k : cols) {
        string v;
        RGB color = t->dim;
        uint8_t at = 0;
        if (k.id == "user") v = fit(q.p->user, 8);
        else if (k.id == "type") v = _(q.g->kind);
        else if (k.id == "threads") v = std::to_string(q.g ? q.g->procs : q.p->threads);
        else if (k.id == "mem") {
            v = bytes((double)q.mem);
            color = q.mem > (1ull << 30) ? t->mem.b : t->fg;
        } else if (k.id == "cpu") {
            double p = cfg.perThread ? q.cpu : q.cpu / std::max<size_t>(1, d.threads.size());
            v = p >= .05 ? num(p) + "%" : "·";
            color = p >= .05 ? t->cpu.at(q.cpu / 400 + .05) : t->faint;
        } else if (k.id == "gpu") {
            v = q.gpu >= .5 ? num(q.gpu, 0) + "%" : "·";
            color = q.gpu >= .5 ? t->gpu.at(q.gpu / 100) : t->faint;
        } else if (k.id == "watts") {
            v = watts(q.watts);
            color = q.watts >= .05 ? t->pow.at(std::min(1.0, std::max(q.watts / wattsMax, q.cpu / 400))) : t->faint;
            at = q.watts >= .5 ? BOLD : 0;
        } else if (k.id == "wh") v = wattHours(q.wh);
        c.put(cx, y, fit(v, k.w, true), color, at);
        cx += k.w;
    }
}

void Ui::list(const Data& d, Rect r) {
    build(d);
    auto [x, y, w, h] = r;
    bool sv = cfg.services;
    int n = (int)rows.size(), ix = x + 2, iw = w - 4, cy = y + 1, last = y + h - 2;
    string title = _(sv ? "services" : "processes");
    if (!onlyGroup.empty() && !sv) title += string(" ") + _("of") + " " + onlyGroup;
    if (!filter.empty() || typing) title += string("  ") + _("filter:") + " " + filter + (typing ? "▏" : "");
    frame(r, t->lstBox, "8", title, string(_("sort:")) + " " + _(cfg.sort) + (cfg.reverse ? " ▴" : " ▾"));
    if (details && !sv && selPid && d.procs.count(selPid) && h > 13) cy = detail(d, r);

    // The name takes what the numbers leave; narrow windows drop the less useful columns.
    bool power = !d.source.empty();
    std::vector<Column> cols;
    if (!sv && iw > 74) cols.push_back({"user", _("user"), 9});
    if (!sv && iw > 84) cols.push_back({"threads", _("threads"), 8});
    if (sv && iw > 58) cols.push_back({"type", _("type"), 11});
    if (sv && iw > 66) cols.push_back({"threads", _("procs"), 6});
    cols.push_back({"mem", "RAM", 7});
    cols.push_back({"cpu", "CPU", 7});
    if (iw > 46 && !d.gpus.empty()) cols.push_back({"gpu", "GPU", 5});
    if (power) cols.push_back({"watts", "~watts", 8});
    if (power && iw > 52) cols.push_back({"wh", "Wh", 7});
    int numbers = 0;
    for (auto& k : cols) numbers += k.w;
    int graphW = iw - numbers > 50 ? 10 : iw - numbers > 32 ? 6 : 0, leftW = iw - numbers - (graphW ? graphW + 1 : 0);

    c.back(x + 1, cy, w - 2, mix(t->bg, t->faint, .3));
    auto head = [&](int hx, int hw, const string& id, const string& s, bool right) {
        bool on = id == cfg.sort;
        c.put(hx, cy, fit(s, hw, right), on ? t->pow.a : t->dim, on ? BOLD | UL : BOLD);
        if (id != "type")
            click({hx, cy, hw, 1}, [this, id] {
                cfg.reverse = cfg.sort == id && !cfg.reverse;
                cfg.sort = id;
            });
    };
    int pidW = sv ? 0 : 8;
    if (pidW) head(ix, 7, "pid", "pid", true);
    head(ix + pidW, std::max(6, leftW - pidW), "name", _(sv ? "service or container" : "program"), false);
    int hx = ix + leftW + (graphW ? graphW + 1 : 0);
    for (auto& k : cols) {
        head(hx, k.w, k.id, k.head, true);
        hx += k.w;
    }
    cy++;

    page = std::max(1, last - cy + 1);
    if (selected()) {
        if (sel < top) top = sel;
        if (sel >= top + page) top = sel - page + 1;
    }
    top = std::clamp(top, 0, std::max(0, n - page));
    double wattsMax = std::max(5.0, d.wTotal * .6);
    for (int i = top; i < n && cy <= last; i++, cy++) {
        auto& q = rows[i];
        if (sv ? q.g->name == selGroup : q.pid == selPid) c.back(x + 1, cy, w - 2, t->sel);
        row(d, q, cy, ix, leftW, graphW, cols, wattsMax);
        click({x + 1, cy, w - 2, 1}, [this, i] {
            if (i >= (int)rows.size()) return;
            if (cfg.services) selGroup = rows[i].g->name;
            else selPid = rows[i].pid;
            sel = i;
        });
    }
    if (!n) c.put(ix, cy, fit(_("nothing matches the filter"), iw), t->dim);
    string s = sv && d.wUnassigned >= .5 ? string(_("no clear owner")) + " " + num(d.wUnassigned) + " W   " : "";
    s += std::to_string(n ? top + 1 : 0) + "–" + std::to_string(std::min(n, top + page)) + " " + _("of") + " " + std::to_string(n);
    s += string("   ") + _(cfg.perThread ? "CPU: 100% = one thread" : "CPU: 100% = whole machine");
    if (width(s) + 6 < w) c.put(x + w - width(s) - 4, y + h - 1, " " + s + " ", t->dim);
}

// ---- windows on top

void Ui::overlay() {
    if (modal == None) return;
    std::vector<std::pair<string, string>> l;
    string title;
    if (modal == Help) {
        title = _("help");
        auto add = [&](const char* k, const char* what) { l.push_back({_(k), _(what)}); };
        add("1 … 8", "show or hide each box");
        add("v", "services and containers, or processes");
        add("enter", "on a service: its processes; on a process: details");
        add("esc", "go back, or clear filter and selection");
        add("↑ ↓ PgUp PgDn Home End", "move along the list");
        add("◂ ▸   r", "change the sort column; reverse it");
        add("f or /   Del", "filter by text; clear the filter");
        add("e   space", "tree; fold a branch");
        add("c   K", "CPU per thread or of the total; kernel threads");
        add("t   k   s", "terminate, kill or pick a signal (asks first)");
        add("b n   g", "previous or next network interface; next GPU");
        add("+ −   z", "slower or faster; pause");
        add("C   q", "colors; quit");
        l.push_back({"", ""});
        add("W", "measured by the chip or its driver");
        add("~ W", "worked out: a share of what was measured");
        add("no clear owner", "measured watts that cannot be pinned on anyone");
        add("not included", "disks, fans or the power supply");
    } else if (modal == Signals) {
        title = string(_("signal for")) + " " + std::to_string(target) + " " + targetName;
        for (auto& s : SIGS) l.push_back({fit(std::to_string(s.n), 3, true) + " " + s.name, _(s.what)});
    } else {
        title = _("confirm");
        string what = sig == SIGKILL ? _("Kill") : sig == SIGTERM ? _("Terminate") : string(_("Send signal")) + " " + std::to_string(sig) + " " + _("to");
        l = {{"", what + " " + targetName + " (" + std::to_string(target) + ")?"}, {"", ""}, {_("y or enter"), _("yes")}, {_("n or esc"), _("no")}};
    }
    int kw = 0, vw = 0;
    for (auto& [k, v] : l) {
        kw = std::max(kw, width(k));
        vw = std::max(vw, width(v));
    }
    int w = std::min(c.w, std::max(kw + vw + 7, width(title) + 8)), h = std::min(c.h, (int)l.size() + 2), x = (c.w - w) / 2, y = (c.h - h) / 2;
    hits.clear();
    for (int i = 0; i < h; i++)
        for (int j = 0; j < w; j++) {
            c.set(x + j, y + i, U' ', t->fg);
            c.back(x + j, y + i, 1, mix(t->bg, t->faint, .25));
        }
    frame({x, y, w, h}, t->pow.b, "", title);
    int off = kw ? kw + 2 : 0;
    for (int i = 0; i < h - 2; i++) {
        if (modal == Signals && i == sigSel) c.back(x + 1, y + 1 + i, w - 2, t->sel);
        c.put(x + 2, y + 1 + i, l[i].first, t->pow.a, BOLD, w - 4);
        c.put(x + 2 + off, y + 1 + i, l[i].second, t->fg, 0, std::max(0, w - 4 - off));
    }
}

void Ui::draw(const Data& d, int W, int H) {
    t = &THEMES[0];
    for (auto& q : THEMES)
        if (q.name == cfg.theme) t = &q;
    hits.clear();
    hidden.clear();
    rows.clear();       // they point into the data of the previous sample
    c.reset(W, H, t->bg);
    if (W < 60 || H < 16) {
        c.put(0, 0, _("talcotop needs 60x16"), t->fg);
        c.put(0, 1, string(_("now:")) + " " + std::to_string(W) + "x" + std::to_string(H), t->dim);
        return;
    }
    header(d);
    auto on = [&](int box) { return (cfg.boxes & box) != 0; };
    auto hide = [&](const char* name) { hidden += (hidden.empty() ? "" : ", ") + string(_(name)); };
    int y = 1, room = H - 2;
    std::vector<int> mid;
    for (int k : {ENERGY, GPU, SENSORS})
        if (on(k)) mid.push_back(k);
    bool low = on(MEMORY) || on(DISKS) || on(NETWORK), under = on(LIST) || low;
    int cpuH = 0, midH = 0;
    if (on(CPU)) cpuH = !under && mid.empty() ? room : std::clamp(room * 27 / 100, 7, d.threads.size() > 48 ? 20 : 14);
    if (!mid.empty()) midH = under ? std::clamp(room * 27 / 100, 6, 14) : room - cpuH;
    if (cpuH) cpu(d, {0, y, W, cpuH});
    y += cpuH;
    if (midH) {
        double total = 0;
        for (int k : mid) total += k == ENERGY ? 1.25 : 1;
        int x = 0;
        for (size_t i = 0; i < mid.size(); i++) {
            int w = i + 1 == mid.size() ? W - x : (int)(W * (mid[i] == ENERGY ? 1.25 : 1) / total);
            Rect r{x, y, w, midH};
            if (mid[i] == ENERGY) energy(d, r);
            else if (mid[i] == GPU) gpu(d, r);
            else sensors(d, r);
            x += w;
        }
        y += midH;
    }
    int h = H - 1 - y;
    if (under && h >= 4) {
        bool left = low && (!on(LIST) || W >= 110);
        int lw = !left ? 0 : on(LIST) ? std::clamp(W * 42 / 100, 44, 84) : W;
        if (low && !left) {
            if (on(MEMORY)) hide("memory");
            if (on(DISKS)) hide("disks");
            if (on(NETWORK)) hide("network");
            hidden += string(" (") + _("8 hides the list") + ")";
        }
        if (left) {
            bool upper = on(MEMORY) || on(DISKS);
            int netH = !on(NETWORK) ? 0 : !upper ? h : h >= 14 ? std::max(6, h * 42 / 100) : 0, upH = h - netH;
            if (on(NETWORK) && !netH) hide("network");
            int memW = !on(MEMORY) ? 0 : on(DISKS) ? lw * 45 / 100 : lw;
            if (memW) memory(d, {0, y, memW, upH});
            if (on(DISKS)) disks(d, {memW, y, lw - memW, upH});
            if (netH) network(d, {0, y + upH, lw, netH});
        }
        if (on(LIST)) list(d, {lw, y, W - lw, h});
    }
    footer(d);
    overlay();
}

// ---- keys and mouse

void Ui::ask(int s, const Data& d) {
    if (cfg.services || !selPid || !d.procs.count(selPid)) {
        toast = _(cfg.services ? "pick a process: v switches to the process view" : "pick a process first with the arrows");
        toastAt = d.now;
        return;
    }
    auto& p = d.procs.at(selPid);
    target = selPid;
    targetStart = p.start;
    targetName = p.comm;
    sig = s;
    sigSel = 0;
    modal = s ? Confirm : Signals;
}

void Ui::fire(const Data& d) {
    modal = None;
    toastAt = d.now;
    // The pid may belong to another process by the time the user confirms: compare when it started.
    string s = slurp("/proc/" + std::to_string(target) + "/stat", 4096);
    uint64_t start = 0;
    if (size_t b = s.rfind(')'); b != string::npos) {
        std::istringstream f(s.substr(b + 2));
        string w;
        for (int i = 0; i < 20 && f >> w; i++) start = strtoull(w.c_str(), nullptr, 10);
    }
    if (!canKill || target <= 1 || start != targetStart) toast = _("that process is gone");
    else if (kill(target, sig) == 0) toast = string(_("signal")) + " " + std::to_string(sig) + " " + _("sent to") + " " + targetName + " (" + std::to_string(target) + ")";
    else toast = string(_("failed:")) + " " + (errno == EPERM ? _("it belongs to another user") : strerror(errno));
}

void Ui::key(const string& k, const Data& d) {
    if (k == "ctrl-c") { quit = true; return; }
    if (k == "ctrl-z") { suspend = true; return; }
    if (modal == Help) { modal = None; return; }
    if (modal == Confirm) {
        if (k == "y" || k == "enter" || (k == "s" && string(_("yes")) != "yes")) fire(d);
        else if (k == "n" || k == "esc" || k == "q") modal = None;
        return;
    }
    if (modal == Signals) {
        int n = (int)SIGS.size();
        if (k == "up") sigSel = (sigSel + n - 1) % n;
        else if (k == "down") sigSel = (sigSel + 1) % n;
        else if (k == "enter") {
            sig = SIGS[sigSel].n;
            modal = Confirm;
        } else if (k == "esc" || k == "q") modal = None;
        return;
    }
    if (typing) {
        if (k == "enter") typing = false;
        else if (k == "esc") {
            typing = false;
            filter.clear();
        } else if (k == "back") {
            while (!filter.empty() && ((unsigned char)filter.back() >> 6) == 2) filter.pop_back();
            if (!filter.empty()) filter.pop_back();
        } else if (k == "up" || k == "down") {
            typing = false;
            move(k == "up" ? -1 : 1);
        } else if (k.size() == 1 || (unsigned char)k[0] >= 0x80) filter += k;
        top = 0;
        return;
    }
    if (k.size() == 1 && k[0] >= '1' && k[0] <= '8') {
        cfg.boxes ^= 1 << (k[0] - '1');
        if (!cfg.boxes) cfg.boxes = LIST;
        return;
    }
    auto cycle = [&](int by) {
        int i = 0, n = (int)SORTS.size();
        for (int j = 0; j < n; j++)
            if (SORTS[j] == cfg.sort) i = j;
        do i = (i + by + n) % n;
        while ((cfg.services && (SORTS[i] == "pid" || SORTS[i] == "user")) || (d.source.empty() && (SORTS[i] == "watts" || SORTS[i] == "wh")));
        cfg.sort = SORTS[i];
        cfg.reverse = false;
        top = 0;
    };
    const int FAR = 1 << 20;
    if (k == "q") quit = true;
    else if (k == "h" || k == "?" || k == "f1") modal = Help;
    else if (k == "up") move(-1);
    else if (k == "down") move(1);
    else if (k == "pgup") move(-page);
    else if (k == "pgdn") move(page);
    else if (k == "home") { move(-1); move(-FAR); }
    else if (k == "end") { move(1); move(FAR); }
    else if (k == "left") cycle(-1);
    else if (k == "right") cycle(1);
    else if (k == "r") cfg.reverse = !cfg.reverse;
    else if (k == "f" || k == "/") typing = true;
    else if (k == "del") filter.clear();
    else if (k == "e") {
        cfg.tree = cfg.services || !cfg.tree;
        cfg.services = false;
    } else if (k == " ") {
        if (cfg.tree && selPid && !folded.erase(selPid)) folded.insert(selPid);
    } else if (k == "c") cfg.perThread = !cfg.perThread;
    else if (k == "K") cfg.kernel = !cfg.kernel;
    else if (k == "v" || k == "tab") {
        cfg.services = !cfg.services;
        onlyGroup.clear();
        top = sel = 0;
        if (cfg.services && (cfg.sort == "pid" || cfg.sort == "user")) cfg.sort = "watts";
    } else if (k == "enter") {
        if (cfg.services && d.groups.count(selGroup)) {
            onlyGroup = selGroup;
            onlyCgroups = d.groups.at(selGroup).cgroups;
            cfg.services = false;
            filter.clear();
            selPid = top = 0;
        } else if (!cfg.services && selPid) details = !details;
    } else if (k == "esc") {
        if (details) details = false;
        else if (!onlyGroup.empty()) {
            onlyGroup.clear();
            cfg.services = true;
            top = 0;
        } else if (!filter.empty()) filter.clear();
        else {
            selPid = 0;
            selGroup.clear();
        }
    } else if (k == "t") ask(SIGTERM, d);
    else if (k == "k") ask(SIGKILL, d);
    else if (k == "s") ask(0, d);
    else if (k == "b") netIndex--;
    else if (k == "n") netIndex++;
    else if (k == "g") gpuIndex++;
    else if (k == "z") paused = !paused;
    else if (k == "+" || k == "=") cfg.ms = std::min(10000, cfg.ms + 250);
    else if (k == "-") cfg.ms = std::max(250, cfg.ms - 250);
    else if (k == "C") {
        size_t i = 0;
        for (size_t j = 0; j < THEMES.size(); j++)
            if (THEMES[j].name == cfg.theme) i = j;
        cfg.theme = THEMES[(i + 1) % THEMES.size()].name;
    }
}

void Ui::event(const Event& e, const Data& d) {
    if (e.t == Event::Key) key(e.key, d);
    else if (modal != None) {
        if (e.t == Event::Click && modal == Help) modal = None;
    } else if (e.t == Event::WheelUp || e.t == Event::WheelDown) move(e.t == Event::WheelUp ? -3 : 3);
    else if (e.t == Event::Click)
        for (size_t i = hits.size(); i-- > 0;) {
            Rect q = hits[i].r;
            if (e.x < q.x || e.x >= q.x + q.w || e.y < q.y || e.y >= q.y + q.h) continue;
            auto run = hits[i].run;
            run();
            break;
        }
}
