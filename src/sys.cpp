#include "sys.hpp"
#include <algorithm>
#include <climits>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>

string g_root;

static string at_root(const string& p) {
    if (g_root.empty() || !(starts(p, "/proc") || starts(p, "/sys") || starts(p, "/run") || starts(p, "/var/lib/lxc"))) return p;
    return g_root + p;
}

string slurp(const string& path, size_t max) {
    int fd = open(at_root(path).c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return "";
    string s;
    char b[8192];
    ssize_t n;
    while (s.size() < max && (n = read(fd, b, std::min(sizeof b, max - s.size()))) > 0) s.append(b, n);
    close(fd);
    return s;
}

double read_num(const string& path, double fallback) {
    string s = slurp(path, 64);
    char* end;
    double v = strtod(s.c_str(), &end);
    return end == s.c_str() ? fallback : v;
}

string read_text(const string& path) { return trim(slurp(path, 4096)); }

std::vector<string> list_dir(const string& dir) {
    std::vector<string> r;
    DIR* p = opendir(at_root(dir).c_str());
    if (!p) return r;
    while (dirent* e = readdir(p))
        if (e->d_name[0] != '.') r.push_back(e->d_name);
    closedir(p);
    std::sort(r.begin(), r.end());
    return r;
}


bool can_read(const string& path) {
    int fd = open(at_root(path).c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd >= 0) close(fd);
    return fd >= 0;
}
bool exists(const string& path) { return access(at_root(path).c_str(), F_OK) == 0; }

string read_link(const string& path) {
    char b[PATH_MAX];
    ssize_t n = readlink(at_root(path).c_str(), b, sizeof b);
    return n > 0 ? string(b, n) : "";
}

string real_path(const string& path) {
    char b[PATH_MAX];
    return realpath(at_root(path).c_str(), b) ? b : "";
}

string base_name(const string& p) {
    size_t i = p.rfind('/');
    return i == string::npos ? p : p.substr(i + 1);
}

string trim(string s) {
    while (!s.empty() && (unsigned char)s.back() <= ' ') s.pop_back();
    size_t i = 0;
    while (i < s.size() && (unsigned char)s[i] <= ' ') i++;
    return s.substr(i);
}

static double clock_of(clockid_t id) {
    timespec t;
    clock_gettime(id, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}
double mono_now() { return clock_of(CLOCK_MONOTONIC); }
double wall_now() { return clock_of(CLOCK_REALTIME); }
