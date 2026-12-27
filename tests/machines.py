"""Made-up machines: directories with a fake /proc, /sys and /run that talcotop reads through TALCOTOP_ROOT."""
import os, struct

NVML = r'''
#include <string.h>
typedef void *D; struct U { unsigned g, m; }; struct M { unsigned long long t, f, u; };
struct P { unsigned pid; unsigned long long mem; unsigned a, b; }; struct S { unsigned pid; unsigned long long at; unsigned sm, m, e, d; };
int nvmlInit_v2(void) { return 0; } int nvmlShutdown(void) { return 0; }
int nvmlDeviceGetCount_v2(unsigned *n) { *n = 1; return 0; }
int nvmlDeviceGetHandleByIndex_v2(unsigned i, D *d) { *d = (void *)(long)(i + 1); return 0; }
int nvmlDeviceGetName(D d, char *b, unsigned n) { strncpy(b, "NVIDIA GeForce RTX 4070", n); return 0; }
int nvmlDeviceGetUtilizationRates(D d, struct U *u) { u->g = 80; u->m = 30; return 0; }
int nvmlDeviceGetMemoryInfo(D d, struct M *m) { m->t = 12ull << 30; m->u = 5ull << 30; m->f = 7ull << 30; return 0; }
int nvmlDeviceGetTemperature(D d, int s, unsigned *t) { *t = 66; return 0; }
int nvmlDeviceGetClockInfo(D d, int k, unsigned *c) { *c = k ? 10501 : 2475; return 0; }
int nvmlDeviceGetPowerUsage(D d, unsigned *p) { *p = 180000; return 0; }
int nvmlDeviceGetEnforcedPowerLimit(D d, unsigned *p) { *p = 200000; return 0; }
int nvmlDeviceGetFanSpeed(D d, unsigned *p) { *p = 45; return 0; }
int nvmlDeviceGetComputeRunningProcesses_v3(D d, unsigned *n, struct P *p) { *n = 1; p->pid = 500; p->mem = 4ull << 30; return 0; }
int nvmlDeviceGetProcessUtilization(D d, struct S *s, unsigned *n, unsigned long long since) { *n = 1; s->pid = 500; s->at = since + 1; s->sm = 78; return 0; }
'''

class Machine:
    def __init__(self, root, name):
        self.root = os.path.join(root, name); self.t = 0; self.procs = {}; self.moving = []
        self.put('/proc/uptime', '1000.0 1.0'); self.put('/proc/loadavg', '1.00 0.50 0.25 1/100 999')
        self.put('/proc/meminfo', 'MemTotal: 16000000 kB\nMemFree: 4000000 kB\nMemAvailable: 9000000 kB\nBuffers: 1000 kB\nCached: 5000000 kB\nSwapTotal: 0 kB\nSwapFree: 0 kB\n')
        self.put('/proc/net/dev', 'h\nh\n eth0: 1000 1 0 0 0 0 0 0 2000 1 0 0 0 0 0 0\n'); self.put('/proc/diskstats', ''); self.put('/proc/self/mounts', '')
    def put(self, path, text):
        """talcotop may be reading: it must find the old text or the new one, never an empty file."""
        p = self.root + path; os.makedirs(os.path.dirname(p), exist_ok=True); text = text if isinstance(text, bytes) else str(text).encode()
        if p.endswith('energy_uj'):     # talcotop keeps this one open, so it is written in place, always with the same length
            with open(p, 'r+b' if os.path.exists(p) else 'wb') as f: f.write(text.zfill(20))
            return
        tmp = os.path.join(os.path.dirname(p), '.new')
        with open(tmp, 'wb') as f: f.write(text)
        os.replace(tmp, p)
    def cpus(self, n, per_core=2, packages=1, vendor='GenuineIntel', model='Intel(R) Core(TM) i7-1165G7 CPU @ 2.80GHz', offline=(), topology=True, mhz=None):
        self.n, self.offline = n, offline
        info = [f'processor\t: {i}\n' + (f'vendor_id\t: {vendor}\n' if vendor else '') + (f'model name\t: {model}\n' if model else '') + (f'cpu MHz\t\t: {mhz}\n' if mhz else '') for i in range(n) if i not in offline]
        self.put('/proc/cpuinfo', '\n'.join(info) + ('' if model else '\nHardware\t: BCM2835\n'))
        cores = n // per_core
        for i in range(n):
            self.put(f'/sys/devices/system/cpu/cpu{i}/online', '1')
            if topology:
                c = i % cores; k = cores // packages
                self.put(f'/sys/devices/system/cpu/cpu{i}/topology/core_id', c % k); self.put(f'/sys/devices/system/cpu/cpu{i}/topology/physical_package_id', c // k)
            if not mhz: self.put(f'/sys/devices/system/cpu/cpu{i}/cpufreq/scaling_cur_freq', 2800000)
    def hwmon(self, i, name, **files):
        self.put(f'/sys/class/hwmon/hwmon{i}/name', name)
        for k, v in files.items(): self.put(f'/sys/class/hwmon/hwmon{i}/{k}', v)
    def gpu(self, card, vendor, device, pdev, **files):
        d = f'/sys/class/drm/{card}/device/'; self.put(d + 'vendor', vendor); self.put(d + 'device', device); self.put(d + 'revision', '0x00'); self.put(d + 'uevent', f'PCI_SLOT_NAME={pdev}\n')
        for k, v in files.items(): self.put(d + k.replace('__', '/'), v)
    def rapl(self, zone, name, watts, start=1000):
        p = f'/sys/class/powercap/{zone}/'; self.put(p + 'name', name); self.put(p + 'max_energy_range_uj', 262143328850)
        self.moving.append(lambda t: self.put(p + 'energy_uj', int((start + watts * t * 1e6) % 262143328850)))
    def proc(self, pid, name, busy=0.0, cgroup=None, drm=None):
        """busy: threads in use. drm(t): fdinfo text of its GPU client."""
        d = f'/proc/{pid}/'; self.put(d + 'cmdline', name + '\0--flag\0'); self.put(d + 'environ', ''); self.put(d + 'cgroup', f'0::{cgroup}\n' if cgroup else '1:cpu:/\n')
        if drm:
            os.makedirs(self.root + d + 'fd', exist_ok=True); os.symlink('/dev/dri/renderD128', self.root + d + 'fd/5')
        def move(t):
            self.put(d + 'stat', f'{pid} ({name}) R 1 1 1 0 -1 0 0 0 0 0 {int(busy * t * 100)} 0 0 0 20 0 4 0 500 0 25000 ' + '0 ' * 28)
            if drm: self.put(d + 'fdinfo/5', drm(t))
        self.procs[pid] = busy; self.moving.append(move)
    def step(self, dt):
        """Advance time. The load of the processes is spread over the first threads."""
        self.t += dt; left = sum(self.procs.values()); rows, tot = [], 0
        for i in range(self.n):
            u = min(1, max(0, left)); left -= u; tot += u
            if i not in self.offline: rows.append(f'cpu{i} {int(u * self.t * 100)} 0 0 {int((1 - u) * self.t * 100)} 0 0 0 0')
        self.put('/proc/stat', f'cpu {int(tot * self.t * 100)} 0 0 {int((self.n - tot) * self.t * 100)} 0 0 0 0\n' + '\n'.join(rows) + '\nintr 0\n')
        for m in self.moving: m(self.t)

def metrics_v2(content, socket, cpu, soc, gfx, cores, act=5000, throttle=0, size=None):
    size = size or {1: 120, 2: 128, 3: 136, 4: 152}[content]; b = bytearray(b'\xff' * size); struct.pack_into('<HBB', b, 0, size, 2, content)
    struct.pack_into('<HH', b, 4, 5500, 5000); struct.pack_into('<8H', b, 8, *[6000] * len(cores), *[0] * (8 - len(cores))); struct.pack_into('<HH', b, 28, act, 0)
    struct.pack_into('<4H', b, 40, socket, cpu, soc, gfx); struct.pack_into('<8H', b, 48, *cores, *[0xffff if not cores else 0] * (8 - len(cores)))
    struct.pack_into('<3H', b, 64, 1500, 1000, 1600); n = len(cores) or 4; struct.pack_into('<8H', b, 88, *[3000] * n, *[0] * (8 - n)); struct.pack_into('<I', b, 108, throttle)
    if content >= 2: struct.pack_into('<Q', b, 120, 0)
    return bytes(b)

def metrics_v3(socket, gfx, all_core, cores):
    b = bytearray(b'\xff' * 264); struct.pack_into('<HBB', b, 0, 264, 3, 0); struct.pack_into('<HH', b, 4, 5500, 5000); struct.pack_into('<16H', b, 8, *[6000] * 16)
    struct.pack_into('<I', b, 112, socket); struct.pack_into('<I', b, 124, gfx); struct.pack_into('<I', b, 132, all_core)
    struct.pack_into('<16H', b, 136, *cores, *[0] * (16 - len(cores))); struct.pack_into('<H', b, 174, 1500); struct.pack_into('<H', b, 186, 1600); struct.pack_into('<16H', b, 190, *[3000] * len(cores), *[0] * (16 - len(cores)))
    return bytes(b)
