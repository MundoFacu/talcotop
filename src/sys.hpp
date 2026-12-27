// Small helpers to read /proc, /sys and /run. Everything here is read only.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using std::string;

// Tests point this at a directory with a fake /proc, /sys and /run (TALCOTOP_ROOT).
extern string g_root;

string slurp(const string& path, size_t max = 1 << 20);
double read_num(const string& path, double fallback = -1);
string read_text(const string& path);
std::vector<string> list_dir(const string& dir);
bool can_read(const string& path);
bool exists(const string& path);
string read_link(const string& path);
string real_path(const string& path);
string base_name(const string& path);
string trim(string s);
double mono_now();
double wall_now();

inline bool starts(const string& s, const char* p) { return s.compare(0, strlen(p), p) == 0; }
inline bool ends(const string& s, const string& p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }
inline uint64_t delta(uint64_t now, uint64_t before) { return now > before ? now - before : 0; }
