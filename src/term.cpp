#include "term.hpp"
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cwchar>
#include <map>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace {
termios saved;
bool haveSaved = false;
volatile sig_atomic_t active = 0;
const char ON[] = "\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[?1000h\x1b[?1006h\x1b[2J";
const char OFF[] = "\x1b[?2026l\x1b[?1006l\x1b[?1000l\x1b[0m\x1b[?25h\x1b[?7h\x1b[?1049l";

void crash(int s) {     // even if it breaks, give the terminal back
    if (active) {
        [[maybe_unused]] auto n = write(1, OFF, sizeof OFF - 1);
        if (haveSaved) tcsetattr(0, TCSANOW, &saved);
    }
    signal(s, SIG_DFL);
    raise(s);
}

int length(unsigned char c) { return c < 0x80 ? 1 : c >> 5 == 6 ? 2 : c >> 4 == 14 ? 3 : c >> 3 == 30 ? 4 : 0; }

void utf8(std::string& o, char32_t c) {
    if (c < 0x80) {
        o += (char)c;
        return;
    }
    if (c < 0x800) o += (char)(0xC0 | c >> 6);
    else {
        if (c < 0x10000) o += (char)(0xE0 | c >> 12);
        else {
            o += (char)(0xF0 | c >> 18);
            o += (char)(0x80 | (c >> 12 & 63));
        }
        o += (char)(0x80 | (c >> 6 & 63));
    }
    o += (char)(0x80 | (c & 63));
}

int color256(RGB c) {
    static const int L[] = {0, 95, 135, 175, 215, 255};
    auto q = [](int v) { return v < 48 ? 0 : v < 115 ? 1 : (v - 35) / 40; };
    int r = q(c.r), g = q(c.g), b = q(c.b), gray = (c.r + c.g + c.b) / 3, gi = gray > 238 ? 23 : gray < 4 ? 0 : (gray - 3) / 10, gv = 8 + 10 * gi;
    auto dist = [&](int x, int y, int z) { return (x - c.r) * (x - c.r) + (y - c.g) * (y - c.g) + (z - c.b) * (z - c.b); };
    return dist(gv, gv, gv) < dist(L[r], L[g], L[b]) ? 232 + gi : 16 + 36 * r + 6 * g + b;
}
}

std::u32string decode(const std::string& s) {
    std::u32string o;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        int n = length(c);
        bool ok = n && i + n <= s.size();
        char32_t v = n == 1 ? c : c & (0xFF >> (n + 1));
        for (int k = 1; ok && k < n; k++) {
            unsigned char x = s[i + k];
            ok = x >> 6 == 2;
            v = v << 6 | (x & 63);
        }
        if (!ok) {
            o += U'?';
            i++;
            continue;
        }
        i += n;
        bool drawing = v >= 0x2500 && v <= 0x28FF, control = v < 32 || (v >= 127 && v < 160);
        bool wide = !drawing && v > 0x2ff && wcwidth((wchar_t)v) != 1;
        o += control || wide ? U'?' : v;
    }
    return o;
}

int width(const std::string& s) { return (int)decode(s).size(); }

std::string fit(const std::string& s, int w, bool right) {
    if (w <= 0) return "";
    auto d = decode(s);
    int n = (int)d.size();
    if (n > w) {
        d.resize(w);
        if (w > 1) d[w - 1] = U'…';
        n = w;
    }
    std::string o;
    for (auto c : d) utf8(o, c);
    return right ? std::string(w - n, ' ') + o : o + std::string(w - n, ' ');
}

void Canvas::reset(int W, int H, RGB bg) {
    w = W;
    h = H;
    cells.assign((size_t)W * H, Cell{U' ', bg, bg, 0});
}
void Canvas::set(int x, int y, char32_t ch, RGB fg, uint8_t at) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    Cell& k = cells[(size_t)y * w + x];
    k.ch = ch;
    k.fg = fg;
    k.at = at;
}
void Canvas::back(int x, int y, int n, RGB bg) {
    for (int i = x; i < x + n; i++)
        if (i >= 0 && y >= 0 && i < w && y < h) cells[(size_t)y * w + i].bg = bg;
}
int Canvas::put(int x, int y, const std::string& s, RGB fg, uint8_t at, int maxw) {
    for (char32_t ch : decode(s)) {
        if (maxw-- <= 0) break;
        set(x++, y, ch, fg, at);
    }
    return x;
}
std::string Canvas::text() const {
    std::string o;
    for (int y = 0; y < h; y++) {
        std::string l;
        for (int x = 0; x < w; x++) utf8(l, cells[(size_t)y * w + x].ch);
        while (!l.empty() && l.back() == ' ') l.pop_back();
        o += l + "\n";
    }
    return o;
}

void Screen::size() {
    winsize z{};
    if (ioctl(1, TIOCGWINSZ, &z) == 0 && z.ws_col && z.ws_row) {
        w = z.ws_col;
        h = z.ws_row;
    }
}

void Screen::enter() {
    if (!haveSaved) {
        haveSaved = tcgetattr(0, &saved) == 0;
        for (int s : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL}) signal(s, crash);
    }
    termios t = saved;
    t.c_iflag &= ~(IXON | ICRNL | INLCR | ISTRIP);
    t.c_lflag &= ~(ICANON | ECHO | ISIG | IEXTEN);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    tcsetattr(0, TCSANOW, &t);
    [[maybe_unused]] auto n = write(1, ON, sizeof ON - 1);
    on = true;
    active = 1;
    invalidate();
    size();
}

void Screen::leave() {
    if (!on) return;
    [[maybe_unused]] auto n = write(1, OFF, sizeof OFF - 1);
    tcsetattr(0, TCSAFLUSH, &saved);
    on = false;
    active = 0;
}

std::string Screen::frame(const Canvas& c) {
    bool full = prev.w != c.w || prev.h != c.h || prev.cells.size() != c.cells.size();
    std::string o = "\x1b[?2026h";          // synchronized update: no tearing where supported
    if (full) o += "\x1b[0m\x1b[2J";
    RGB fg, bg;
    int at = -1, cx = -1, cy = -1;
    auto n = [](int v) { return std::to_string(v); };
    auto color = [&](RGB k, int base) {
        if (truecolor) o += "\x1b[" + n(base) + ";2;" + n(k.r) + ";" + n(k.g) + ";" + n(k.b) + "m";
        else o += "\x1b[" + n(base) + ";5;" + n(color256(k)) + "m";
    };
    for (int y = 0; y < c.h; y++)
        for (int x = 0; x < c.w; x++) {
            size_t i = (size_t)y * c.w + x;
            const Cell& k = c.cells[i];
            if (!full && k == prev.cells[i]) continue;
            if (cx != x || cy != y) o += "\x1b[" + n(y + 1) + ";" + n(x + 1) + "H";
            bool all = k.at != at;
            if (all) {
                o += "\x1b[0";
                if (k.at & BOLD) o += ";1";
                if (k.at & UL) o += ";4";
                o += "m";
                at = k.at;
            }
            if (all || fg != k.fg) color(fg = k.fg, 38);
            if (all || bg != k.bg) color(bg = k.bg, 48);
            utf8(o, k.ch);
            cx = x + 1;
            cy = y;
        }
    o += "\x1b[?2026l";
    prev = c;
    return o;
}

void Screen::flush(const Canvas& c) {
    std::string o = frame(c);
    size_t i = 0;
    int tries = 0;
    while (i < o.size()) {
        ssize_t n = write(1, o.data() + i, o.size() - i);
        if (n > 0) {
            i += n;
            tries = 0;
        } else if (n < 0 && errno == EAGAIN && tries++ < 20) {
            pollfd p{1, POLLOUT, 0};
            poll(&p, 1, 100);
        } else if (!(n < 0 && errno == EINTR)) {
            invalidate();           // it was cut short: draw everything next time
            break;
        }
    }
}

// Takes whole keys out of the buffer. `idle`: nothing else came, so a lone ESC is the key and not the start of a sequence.
std::vector<Event> parse_input(std::string& b, bool idle) {
    static const std::map<std::string, std::string> KEYS{
        {"[A", "up"}, {"[B", "down"}, {"[C", "right"}, {"[D", "left"}, {"OA", "up"}, {"OB", "down"}, {"OC", "right"}, {"OD", "left"},
        {"[H", "home"}, {"[F", "end"}, {"OH", "home"}, {"OF", "end"}, {"[1~", "home"}, {"[4~", "end"}, {"[7~", "home"}, {"[8~", "end"},
        {"[5~", "pgup"}, {"[6~", "pgdn"}, {"[3~", "del"}, {"OP", "f1"}, {"[11~", "f1"}};
    std::vector<Event> r;
    auto key = [&](const std::string& k) { r.push_back({Event::Key, k}); };
    size_t i = 0;
    while (i < b.size()) {
        unsigned char c = b[i];
        if (c == 27) {
            bool alone = i + 1 >= b.size();
            if (alone && !idle) break;
            if (alone || (b[i + 1] != '[' && b[i + 1] != 'O')) {
                key("esc");
                i++;
                continue;
            }
            size_t j = i + 2;
            if (b[i + 1] == '[')
                while (j < b.size() && ((unsigned char)b[j] < 0x40 || (unsigned char)b[j] > 0x7e)) j++;
            if (j >= b.size()) {
                if (idle) i = b.size();
                break;
            }
            std::string s = b.substr(i + 1, j - i);
            i = j + 1;
            int button = 0, x = 0, y = 0;
            char end = 0;
            if (s.size() > 2 && s[1] == '<') {
                if (sscanf(s.c_str(), "[<%d;%d;%d%c", &button, &x, &y, &end) != 4) continue;
                auto t = button == 64 ? Event::WheelUp : button == 65 ? Event::WheelDown : button == 0 && end == 'M' ? Event::Click : Event::None;
                if (t != Event::None) r.push_back({t, "", x - 1, y - 1});
            } else if (auto it = KEYS.find(s); it != KEYS.end()) key(it->second);
            continue;
        }
        int n = length(c) ? length(c) : 1;
        if (i + n > b.size()) {
            if (!idle) break;
            n = 1;
        }
        if (c == 13 || c == 10) key("enter");
        else if (c == 127 || c == 8) key("back");
        else if (c == 9) key("tab");
        else if (c == 3) key("ctrl-c");
        else if (c == 26) key("ctrl-z");
        else if (c >= 32) key(b.substr(i, n));
        i += n;
    }
    b.erase(0, i);
    return r;
}
