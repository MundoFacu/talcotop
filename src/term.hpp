// The terminal: raw mode, mouse, and a canvas that only sends the cells that changed.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct RGB {
    uint8_t r = 0, g = 0, b = 0;
    bool operator==(const RGB&) const = default;
};
inline RGB mix(RGB a, RGB b, double t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    auto f = [&](int x, int y) { return (uint8_t)(x + (y - x) * t + .5); };
    return {f(a.r, b.r), f(a.g, b.g), f(a.b, b.b)};
}
struct Grad {
    RGB a, b, c;
    RGB at(double t) const { return t < .5 ? mix(a, b, t * 2) : mix(b, c, t * 2 - 1); }
};

enum : uint8_t { BOLD = 1, UL = 4 };
struct Cell {
    char32_t ch = ' ';
    RGB fg, bg;
    uint8_t at = 0;
    bool operator==(const Cell&) const = default;
};

struct Canvas {
    int w = 0, h = 0;
    std::vector<Cell> cells;
    void reset(int W, int H, RGB bg);
    void set(int x, int y, char32_t ch, RGB fg, uint8_t at = 0);
    void back(int x, int y, int n, RGB bg);
    int put(int x, int y, const std::string& s, RGB fg, uint8_t at = 0, int maxw = 1 << 20);     // returns the next x
    std::string text() const;       // without colors, for tests
};

// UTF-8 to cells one column wide. What cannot be shown safely becomes '?': process names come from anyone.
std::u32string decode(const std::string& s);
int width(const std::string& s);
std::string fit(const std::string& s, int w, bool right = false);

struct Screen {
    bool truecolor = true;
    int w = 80, h = 24;
    void enter();
    void leave();
    void size();
    std::string frame(const Canvas& c);         // the bytes to send
    void flush(const Canvas& c);
    void invalidate() { prev.cells.clear(); }
private:
    bool on = false;
    Canvas prev;
};

struct Event {
    enum T { None, Key, Click, WheelUp, WheelDown } t = None;
    std::string key;
    int x = 0, y = 0;
};
std::vector<Event> parse_input(std::string& buf, bool idle);
