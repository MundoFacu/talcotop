#!/usr/bin/env python3
"""Tests: made-up machines, the interface inside a pty, and this machine against other sources. Only signals processes it creates."""
import fcntl, json, os, pty, re, select, shutil, signal, struct, subprocess, sys, tempfile, termios, threading, time
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from machines import NVML, Machine, metrics_v2, metrics_v3

BIN = os.path.abspath(sys.argv[1]); TMP = tempfile.mkdtemp(prefix='talcotop-test-'); failed = 0
ENV = dict(os.environ, TERM='xterm-256color', COLORTERM='truecolor', LC_ALL='C.UTF-8', XDG_CONFIG_HOME=TMP + '/config')
CI = bool(os.environ.get('CI'))     # shared runners are noisy: comparisons are looser there

def ok(name, cond, extra=''):
    global failed; failed += not cond; print(('ok    ' if cond else 'FAIL  ') + name + (f'   {extra}' if extra != '' else ''), flush=True); return cond
def near(a, b, tol, rel=0): return a is not None and abs(a - b) <= max(tol, rel * abs(b))
def talcotop(*args, env=None, **kw): return subprocess.run([BIN, *args], capture_output=True, text=True, env=env or ENV, **kw)

# ---- made-up machines

def measure(m, env=None):
    """Two samples 1.5 s apart, while the fake counters move."""
    m.step(1); e = dict(ENV, TALCOTOP_ROOT=m.root, **(env or {}))
    p = subprocess.Popen([BIN, '--json', '--samples', '2', '--ms', '1500'], stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=e, text=True)
    out = []; reader = threading.Thread(target=lambda: out.extend(p.communicate())); reader.start(); last = time.time()
    while reader.is_alive():
        time.sleep(.05); now = time.time(); m.step(now - last); last = now
    j = json.loads(out[0]); assert p.returncode == 0, out[1]
    for size in ('80x24', '160x48', '250x70'):
        for keys in ('', 'v', 'g'):
            r = talcotop('--dump', size, '--samples', '1', '--keys', keys, env=e); assert r.returncode == 0 and len(r.stdout.split('\n')) == int(size.split('x')[1]) + 1, (size, keys, r.stderr)
    j['screen'] = talcotop('--dump', '180x50', '--samples', '1', env=e).stdout
    return j
def part(j, name): return next((p['watts'] for p in j['power']['parts'] if p['name'] == name), None)
def temp(j, name): return next((t['c'] for t in j['temps'] if t['name'] == name), None)
def service(j, name): return next((s for s in j['services'] if s['name'] == name), {})
def process(j, pid): return next((s for s in j['processes'] if s['pid'] == pid), {})

def intel_laptop():
    m = Machine(TMP, 'intel'); m.cpus(8, offline=(7,))
    m.rapl('intel-rapl:0', 'package-0', 20, start=262143328850 - 21e6); m.rapl('intel-rapl:0:0', 'core', 12); m.rapl('intel-rapl:0:1', 'uncore', 5); m.rapl('intel-rapl:1', 'psys', 40)     # the package counter wraps around
    m.hwmon(0, 'coretemp', temp1_input=61000, temp1_label='Package id 0', temp2_input=60000, temp2_label='Core 0', temp5_input=58000, temp5_label='Core 3'); m.hwmon(1, 'thinkpad', fan1_input=3200, pwm1=128, temp1_input=0); m.hwmon(2, 'iwlwifi_1', temp1_input=44000)
    m.gpu('card1', '0x8086', '0x9a49', '0000:00:02.0'); m.put('/sys/class/drm/card1/gt_act_freq_mhz', 1100)
    for k, v in dict(type='Battery', capacity=73, status='Discharging', power_now=18500000).items(): m.put('/sys/class/power_supply/BAT0/' + k, v)
    m.put('/sys/class/power_supply/hidpp/type', 'Battery'); m.put('/sys/class/power_supply/hidpp/scope', 'Device'); m.put('/sys/class/power_supply/hidpp/capacity', 5)     # a wireless mouse
    m.proc(500, 'game', 2, '/user.slice/user-1000.slice/user@1000.service/app.slice/app-gnome-org.example.Game-500.scope', lambda t: f'drm-driver:\ti915\ndrm-pdev:\t0000:00:02.0\ndrm-client-id:\t7\ndrm-engine-render:\t{int(t * .6e9)} ns\ndrm-engine-video:\t{int(t * .1e9)} ns\n')
    j = measure(m); w = j['power']; g = j['gpus'][0]
    ok('Intel laptop: RAPL, with the counter wrapping around', w['source'] == 'RAPL' and near(w['total_w'], 20, 3) and near(part(j, 'CPU'), 12, 2) and near(part(j, 'GPU'), 5, 1), w['parts'])
    ok('Intel laptop: GPU usage from fdinfo', near(g['pct'], 60, 9) and g['mhz'] == 1100 and near(process(j, 500)['gpu_pct'], 60, 9), g['pct'])
    ok('Intel laptop: the application gets its name', near(service(j, 'Game').get('cpu_thread_pct'), 200, 30), [s['name'] for s in j['services']])
    ok('Intel laptop: package and core temperatures', temp(j, 'CPU') == 61 and j['cores'][0]['temp_c'] == 60 and j['cores'][3]['temp_c'] == 58 and temp(j, 'thinkpad') is None and temp(j, 'Wi-Fi') == 44)
    ok('Intel laptop: fan, battery, CPU that is off', j['fans'][0]['rpm'] == 3200 and near(j['fans'][0]['pct'], 50, 1) and 'battery 73%' in j['screen'] and '18.5 W' in j['screen'] and ' off' in j['screen'], j['fans'])

def amd_desktop():
    m = Machine(TMP, 'desktop'); m.cpus(12, vendor='AuthenticAMD', model='AMD Ryzen 5 5600X 6-Core Processor')
    m.rapl('intel-rapl:0', 'package-0', 65); m.rapl('intel-rapl:0:0', 'core', 3)
    m.hwmon(0, 'k10temp', temp1_input=75000, temp1_label='Tctl', temp3_input=65000, temp3_label='Tdie', temp4_input=60000, temp4_label='Tccd1')
    m.hwmon(1, 'nct6798', fan1_input=0, pwm1=255, fan2_input=1150, pwm2=102, fan3_input=780, pwm3=89, fan3_label='Rear', temp1_input=38000, temp1_label='SYSTIN', temp2_input=127000, temp2_label='AUXTIN1', temp3_input=-62000, temp3_label='AUXTIN2')
    m.hwmon(2, 'nvme', temp1_input=45850); m.hwmon(3, 'jc42', temp1_input=41000); m.hwmon(4, 'drivetemp', temp1_input=34000); m.put('/sys/class/hwmon/hwmon4/device/block/sda/x', '')
    m.gpu('card0', '0x1002', '0x73bf', '0000:0b:00.0', gpu_busy_percent=50, mem_info_vram_used=2 << 30, mem_info_vram_total=16 << 30, pp_dpm_mclk='0: 96Mhz\n1: 1000Mhz *\n', hwmon__hwmon5__temp1_input=60000, hwmon__hwmon5__power1_average=150000000, hwmon__hwmon5__power1_cap=255000000, hwmon__hwmon5__freq1_input=2100000000, power__runtime_status='active')
    m.hwmon(5, 'amdgpu', fan1_input=1400, pwm1=77, temp1_input=60000); p = '/sys/bus/pci/devices/0000:01:00.0/'; m.put(p + 'vendor', '0x10de'); m.put(p + 'class', '0x030000'); m.put(p + 'device', '0x2786'); m.put(p + 'power/runtime_status', 'suspended')
    m.proc(500, 'render', 3, '/docker/' + 'ab' * 32, lambda t: f'drm-driver:\tamdgpu\ndrm-pdev:\t0000:0b:00.0\ndrm-client-id:\t9\ndrm-engine-gfx:\t{int(t * .5e9)} ns\ndrm-memory-vram:\t2048 KiB\n'); m.proc(501, 'other', 1, '/system.slice/other.service')
    j = measure(m); w = j['power']; gs = j['gpus']
    ok('AMD desktop: package watts, ignoring the odd "core" counter', near(part(j, 'CPU'), 65, 5) and near(part(j, 'GPU 1'), 150, .1) and near(w['total_w'], 215, 6), w['parts'])
    ok('AMD desktop: discrete GPU', gs[0]['watts'] == 150 and gs[0]['temp_c'] == 60 and gs[0]['mhz'] == 2100 and not gs[0]['integrated'], gs[0]['name'])
    ok('AMD desktop: a GPU that is powered off is left alone', gs[1]['asleep'] and gs[1]['watts'] is None, gs[1]['name'])
    ok('AMD desktop: Tdie wins over Tctl, dead board sensors are dropped', temp(j, 'CPU') == 65 and temp(j, 'SYSTIN') == 38 and temp(j, 'AUXTIN1') is None and temp(j, 'AUXTIN2') is None and temp(j, 'sda') == 34 and temp(j, 'RAM 1') == 41, [t['name'] for t in j['temps']])
    names = {f['name']: f['rpm'] for f in j['fans']}; ok('AMD desktop: board fans; the empty header stays off the screen', names.get('Rear') == 780 and names.get('nct6798 fan2') == 1150 and '780 rpm' in j['screen'] and 'nct6798 fan1' not in j['screen'], names)
    c = service(j, 'ab' * 6); ok('AMD desktop: container without Docker access, GPU watts to its owner', c.get('kind') == 'container' and near(c.get('watts'), 150 + 65 * .7 * .75, 20) and near(service(j, 'other').get('watts'), 65 * .7 * .25, 4), (c, service(j, 'other').get('watts')))
    if os.geteuid():
        for z in ('intel-rapl:0', 'intel-rapl:0:0'): os.chmod(f'{m.root}/sys/class/powercap/{z}/energy_uj', 0)
        m.moving = m.moving[2:]; j = measure(m); ok('AMD desktop: locked RAPL is explained, the GPU still counts', j['power']['source'] == 'GPU' and near(j['power']['total_w'], 150, .1) and 'root only' in j['screen'] and 'setcap' in j['screen'])

def plain_vm():
    m = Machine(TMP, 'vm'); m.cpus(2, per_core=1, model='QEMU Virtual CPU version 2.5+', topology=False, mhz=2400.0); m.proc(500, 'nginx', .5); m.proc(501, 'nginx', .5)
    j = measure(m); s = service(j, 'nginx')
    ok('virtual machine: nothing to read, nothing made up', j['power']['source'] == '' and j['power']['total_w'] is None and s['watts'] is None and j['cpu_temp_c'] is None and not j['gpus'] and not j['fans'] and not j['temps'])
    ok('virtual machine: without systemd it groups by program', s['procs'] == 2 and near(s['cpu_thread_pct'], 100, 20) and 'no power readings' in j['screen'] and '2.40 GHz' in j['screen'] and '~watts' not in j['screen'], s)

def arm_board():
    m = Machine(TMP, 'arm'); m.cpus(4, per_core=1, vendor='', model='', topology=False); m.put('/sys/class/thermal/thermal_zone0/type', 'cpu-thermal'); m.put('/sys/class/thermal/thermal_zone0/temp', 52000); m.hwmon(0, 'pwmfan', fan1_input=4100, pwm1=200); m.proc(500, 'app', 1, '/system.slice/app.service')
    j = measure(m); ok('ARM board: name, thermal zone and fan', j['cpu'] == 'BCM2835' and j['cpu_temp_c'] == 52 and j['fans'][0]['rpm'] == 4100, (j['cpu'], j['cpu_temp_c']))

def nvidia():
    cc = shutil.which('cc') or shutil.which('gcc') or shutil.which('clang')
    if not cc: return print('--    no C compiler for the fake NVML')
    with open(TMP + '/nvml.c', 'w') as f: f.write(NVML)
    subprocess.run([cc, '-shared', '-fPIC', '-w', TMP + '/nvml.c', '-o', TMP + '/nvml.so'], check=True)
    m = Machine(TMP, 'nvidia'); m.cpus(8); m.rapl('intel-rapl:0', 'package-0', 50); m.gpu('card0', '0x10de', '0x2786', '0000:01:00.0'); m.proc(500, 'python3', 1, '/system.slice/train.service')
    j = measure(m, dict(TALCOTOP_NVML=TMP + '/nvml.so')); g = j['gpus'][0]; s = service(j, 'train')
    ok('NVIDIA: readings from NVML', g['name'] == 'GeForce RTX 4070' and g['watts'] == 180 and g['pct'] == 80 and g['fan_pct'] == 45 and near(j['power']['total_w'], 230, 5), g)
    ok('NVIDIA: usage and watts by process', process(j, 500)['gpu_pct'] == 78 and s['watts'] > 160 and '45%' in j['screen'], s)

def apus():
    def run(name, table, hw, vendor='AuthenticAMD', cores=4):
        m = Machine(TMP, 'apu-' + name); m.cpus(cores * 2, vendor=vendor, model='AMD Ryzen'); m.gpu('card1', '0x1002', '0x1681', '0000:06:00.0', gpu_metrics=table, gpu_busy_percent=50, hwmon__hwmon2__power1_input=hw, hwmon__hwmon2__temp1_input=50000); m.proc(500, 'job', 2, '/system.slice/job.service'); return measure(m)
    j = run('rail', metrics_v2(1, 30000, 0xffff, 3000, 20000, [4000, 4000, 2000, 2000]), 30000000); ok('APU v2.1, one rail for cores and GPU', near(part(j, 'CPU'), 12, .1) and near(part(j, 'GPU'), 8, .1) and near(part(j, 'SoC'), 3, .1) and near(j['power']['total_w'], 30, .1), j['power']['parts'])
    j = run('rails', metrics_v2(2, 25000, 14000, 4000, 0xffff, [3000, 3000, 3000, 3000]), 25000000); ok('APU v2.2, CPU measured apart', near(part(j, 'CPU'), 14, .1) and part(j, 'GPU') is None and near(part(j, 'other'), 7, .1), j['power']['parts'])
    j = run('watts', metrics_v2(2, 25, 14, 4, 0xffff, [3, 3, 3, 3]), 25000000); ok('APU that reports watts and not milliwatts', near(j['power']['total_w'], 25, .1) and near(part(j, 'CPU'), 14, .1), j['power']['total_w'])
    j = run('nocores', metrics_v2(1, 15000, 0xffff, 2000, 9000, []), 15000000); ok('APU without watts by core', near(part(j, 'CPU+GPU'), 9, .1) and j['cores'][0]['watts'] is None, j['power']['parts'])
    j = run('v3', metrics_v3(45000, 12000, 20000, [2500] * 8), 45000000, cores=8); ok('APU v3.0', near(j['power']['total_w'], 45, .1) and near(part(j, 'CPU'), 20, .1) and near(part(j, 'GPU'), 12, .1) and near(j['cores'][7]['watts'], 2.5, .1), j['power']['parts'])
    for name, bad in (('short', metrics_v2(1, 30000, 0, 0, 0, [1])[:60]), ('future', struct.pack('<HBB', 300, 9, 0) + b'\1' * 296), ('v3 of another size', struct.pack('<HBB', 280, 3, 0) + b'\1' * 276), ('empty', b'')):
        j = run('bad-' + name.replace(' ', ''), bad, 20000000); ok(f'APU table refused: {name}', j['power']['source'] in ('', 'GPU') and j['gpus'][0]['name'] != '', j['power']['source'])

def big_server():
    m = Machine(TMP, 'server'); m.cpus(256, packages=2, vendor='AuthenticAMD', model='AMD EPYC 7763 64-Core Processor'); m.rapl('intel-rapl:0', 'package-0', 150); m.rapl('intel-rapl:1', 'package-1', 130); m.proc(500, 'qemu-kvm', 40, '/qemu.slice/101.scope'); m.proc(501, 'sh', 1, '/lxc/202/ns/init.scope')
    j = measure(m); ok('two sockets, 256 threads', len(j['cores']) == 128 and near(j['power']['total_w'], 280, 20) and service(j, 'VM 101').get('kind') == 'vm' and service(j, 'LXC 202').get('kind') == 'container', (len(j['cores']), j['power']['total_w']))

def proxmox():
    m = Machine(TMP, 'proxmox'); m.cpus(8, model='Intel(R) Core(TM) i7-6700 CPU @ 3.40GHz'); m.rapl('intel-rapl:0', 'package-0', 30); m.rapl('intel-rapl:0:0', 'core', 20)
    m.hwmon(0, 'nct6792', temp1_input=123000, temp1_label='SYSTIN', temp2_input=30000, temp2_label='CPUTIN', temp4_input=113000, temp4_label='AUXTIN1'); m.hwmon(1, 'i350bb', temp1_input=47000, temp1_label='loc1')
    m.put('/proc/net/dev', 'h\nh\n' + ''.join(f' {n}: 1000 1 0 0 0 0 0 0 2000 1 0 0 0 0 0 0\n' for n in ('vmbr0', 'fwbr129i0', 'fwpr129p0', 'fwln129i0', 'veth129i0', 'tap200i0')))
    m.put('/var/lib/lxc/129/config', 'lxc.arch = amd64\nlxc.uts.name = web\n'); m.put('/var/lib/lxc/shop/config', 'lxc.uts.name = shop\n')
    m.proc(500, 'lxc-start', 0, '/lxc.monitor/129'); m.proc(501, 'nginx', 1, '/lxc/129/ns/system.slice/nginx.service'); m.proc(502, 'node', 1, '/lxc/129/ns/system.slice/docker-' + 'ab' * 32 + '.scope'); m.proc(503, 'sh', .5, '/lxc.payload.shop/init.scope'); m.proc(504, 'sh', .1, '/lxc/130/ns/init.scope')
    m.proc(510, 'kvm', 1, '/qemu.slice/200.scope'); m.put('/proc/510/cmdline', '/usr/bin/kvm\0-id\x00200\0-name\0firewall,debug-threads=on\0-no-shutdown\0'); m.proc(511, 'helper', 0, '/qemu.slice/200.scope'); m.proc(512, 'kvm', 0, '/qemu.slice/201.scope')
    j = measure(m); names = sorted(s['name'] for s in j['services']); c = service(j, 'LXC 129 web')
    ok('Proxmox: guests go by number and name', names == ['LXC 129 web', 'LXC 130', 'LXC shop', 'VM 200 firewall', 'VM 201'], names)
    ok('Proxmox: Docker inside an LXC counts for that LXC', c.get('procs') == 3 and near(c.get('cpu_thread_pct'), 200, 30) and c['watts'] > service(j, 'VM 200 firewall')['watts'] * 1.5, c)
    ok('Proxmox: floating board sensors and firewall interfaces are left out', temp(j, 'SYSTIN') is None and temp(j, 'AUXTIN1') is None and temp(j, 'CPUTIN') == 30 and temp(j, 'LAN') == 47 and sorted(n['name'] for n in j['net']) == ['tap200i0', 'vmbr0'], [n['name'] for n in j['net']])

def machines():
    def one(f):
        try: f()
        except Exception as e: ok(f.__name__, False, repr(e))
    with ThreadPoolExecutor(4) as ex: list(ex.map(one, (apus, intel_laptop, amd_desktop, plain_vm, arm_board, nvidia, big_server, proxmox)))

# ---- interface

def sizes():
    def one(a):
        W, H, keys, lang = a; r = talcotop('--demo', '--dump', f'{W}x{H}', '--samples', '1', '--keys', keys, '--lang', lang); L = r.stdout.split('\n')[:-1]
        return None if r.returncode == 0 and len(L) == H and max(map(len, L)) <= W else (a, r.returncode, r.stderr[-200:])
    todo = [(W, H, k, l) for W, H in [(1, 1), (59, 15), (60, 16), (80, 24), (100, 30), (110, 24), (160, 48), (237, 63), (400, 120)] for k in ('', 'v', 'h', '8', '1234', '567', '12345678', '234567', 've ', 'g') for l in ('en', 'es')]
    with ThreadPoolExecutor(4) as ex: bad = [x for x in ex.map(one, todo) if x]
    ok(f'{len(todo)} combinations of size, boxes and language', not bad, bad[:2] or '')

class Tui:
    def __init__(s, w=160, h=48, *args):
        s.pid, s.fd = pty.fork()
        if not s.pid: os.execve(BIN, [BIN, '--ms', '500', '--lang', 'en', *args], ENV)
        s.size(w, h); s.buf = b''; s.read(2)
    def size(s, w, h): fcntl.ioctl(s.fd, termios.TIOCSWINSZ, struct.pack('HHHH', h, w, 0, 0))
    def read(s, secs):
        out = b''; end = time.time() + secs
        while time.time() < end:
            if select.select([s.fd], [], [], .05)[0]:
                try: out += os.read(s.fd, 65536)
                except OSError: break
        s.buf += out; return re.sub(r'\x1b\[[?0-9;]*[A-Za-z]', '', out.decode('utf8', 'replace'))
    def key(s, k, secs=.4): os.write(s.fd, k.encode()); return s.read(secs)
    def end(s, secs=4):
        t = time.time()
        while time.time() - t < secs:
            s.read(.05); p, st = os.waitpid(s.pid, os.WNOHANG)
            if p: return st
        os.kill(s.pid, 9); os.waitpid(s.pid, 0); return None

def interactive():
    name = f'tt{os.getpid()}'; prey = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(300)', name]); t = Tui()
    try:
        ok('alternate screen and mouse', b'\x1b[?1049h' in t.buf and b'\x1b[?1006h' in t.buf)
        t.key('v'); t.key('/'); t.key(name); t.key('\r'); t.key('\x1b[B')
        ok('asks before a signal', 'Terminate' in t.key('t') and prey.poll() is None); t.key('n'); time.sleep(.2); ok('no means no', prey.poll() is None)
        t.key('\r', .3); t.key('t'); t.key('y', .6); ok('yes sends TERM to the chosen one', prey.poll() == -signal.SIGTERM, prey.poll())
        t.key('\x1b', .3); t.key('\x1b', .3); t.size(90, 28); ok('keeps going in a smaller window', len(t.read(1.2)) > 200)
        t.key('\x1b[<0;30;12M'); t.key('\x1b[<65;30;20M'); t.key('e'); t.key(' '); t.key('C'); a = time.time(); t.key('q', .1); st = t.end()
        ok('q leaves the terminal as it was', st == 0 and t.buf.rstrip().endswith(b'\x1b[?1049l'), f'{time.time() - a:.1f} s'); ok('saves the settings', 'theme=night' in open(ENV['XDG_CONFIG_HOME'] + '/talcotop/config').read())
    finally:
        if prey.poll() is None: prey.kill()
        prey.wait()
    t = Tui(100, 30); os.kill(t.pid, signal.SIGTERM); st = t.end(); ok('SIGTERM gives the terminal back', st == 0 and b'\x1b[?1049l' in t.buf)
    t = Tui(120, 40, '--demo', '--defaults'); t.key('v'); t.key('\x1b[B'); t.key('t'); s = t.key('y', .8); t.key('q', .1); ok('the demo cannot signal anyone', 'gone' in s and t.end() == 0)

# ---- this machine

def stat():
    v = [int(x) for x in open('/proc/stat').readline().split()[1:9]]; return sum(v), v[3] + v[4]

def here():
    burn = subprocess.Popen([sys.executable, '-c', 'while 1: pass']); nasty = subprocess.Popen(['x\x1b[2J\x1b]0;hello\x07y', '-c', 'import time; time.sleep(60)'], executable=sys.executable)
    try:
        time.sleep(.3); hw = [f'/sys/class/hwmon/{h}/power1_input' for h in os.listdir('/sys/class/hwmon')] if os.path.isdir('/sys/class/hwmon') else []; hw = next((h for h in hw if os.path.exists(h) and open(os.path.dirname(h) + '/name').read().strip() == 'amdgpu'), None)
        p = subprocess.Popen([BIN, '--json', '--samples', '2', '--ms', '5000'], stdout=subprocess.PIPE, env=ENV); time.sleep(.5); a = stat(); w = []; end = time.time() + 4.6
        while time.time() < end:
            if hw: w.append(int(open(hw).read()) / 1e6)
            time.sleep(.1)
        b = stat(); j = json.loads(p.communicate()[0]); ref = 100 * (1 - (b[1] - a[1]) / (b[0] - a[0])); loose = 3 if CI else 1
        ok('CPU against /proc/stat', near(j['cpu_pct'], ref, 6 * loose), f"{j['cpu_pct']:.1f} / {ref:.1f} %")
        ok('a process using one thread', process(j, burn.pid).get('cpu_thread_pct', 0) > 80 / loose, process(j, burn.pid))
        m = {l.split(':')[0]: int(l.split()[1]) * 1024 for l in open('/proc/meminfo')}; ok('memory against meminfo', near(j['mem_used'], m['MemTotal'] - m['MemAvailable'], 4e8 * loose))
        c = sum(x['cpu_thread_pct'] for x in j['services']) / os.cpu_count(); inside = any(map(os.path.exists, ('/.dockerenv', '/run/.containerenv')))     # there the other processes are out of sight
        if not inside: ok('the services add up to the CPU', near(c, j['cpu_pct'], 6 * loose, .2), f"{c:.1f} / {j['cpu_pct']:.1f} %")
        W = j['power']
        if W['total_w'] is not None:
            ok('the parts add up to the total', near(sum(x['watts'] for x in W['parts']), W['total_w'], .1)); s = sum(x['watts'] for x in j['services']); ok('nobody gets watts that were not measured', s <= W['total_w'] + .1, f"{s:.1f} of {W['total_w']:.1f} W")
            if w and W['source'] == 'gpu_metrics': ok('watts against hwmon', near(W['total_w'], sum(w) / len(w), 5, .25), f"{W['total_w']:.1f} / {sum(w) / len(w):.1f} W")
        d = subprocess.run([BIN, '--dump', '200x60', '--ansi', '--samples', '1', '--keys', 'v/x'], capture_output=True, env=ENV).stdout
        ok('a process name cannot send escapes to the terminal', b'\x1b]0' not in d and d.count(b'\x1b[2J') == 1 and b'\x07' not in d)
    finally:
        for p in (burn, nasty): p.kill(); p.wait()

def cost():
    t = Tui(); t.key('v'); f = lambda: sum(map(int, open(f'/proc/{t.pid}/stat').read().rsplit(')', 1)[1].split()[11:13])) / os.sysconf('SC_CLK_TCK'); rss = lambda: int(re.search(r'VmRSS:\s+(\d+)', open(f'/proc/{t.pid}/status').read())[1]) / 1024
    a, m = f(), rss(); t.key('+' * 6, .1); t.read(12); c = (f() - a) / 12 * 100; ok('costs little', c < (25 if CI else 8), f'{c:.1f}% of a thread, {rss():.0f} MB (+{rss() - m:.1f})'); t.key('q', .1); t.end()

parts = dict(machines=machines, sizes=sizes, interactive=interactive, here=here, cost=cost)
try:
    for n in sys.argv[2:] or parts: parts[n]()
finally: shutil.rmtree(TMP, ignore_errors=True)
print(f'{failed} failed' if failed else 'all good'); sys.exit(failed > 0)
