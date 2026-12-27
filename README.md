# talcotop

A terminal monitor for Linux that answers one question first: **what is using my machine, and how many watts does each thing take?**

![talcotop showing services with their watts](docs/services.png)

CPU, GPU, fans, temperatures, memory, disks, network and processes on one screen, in the spirit of [btop](https://github.com/aristocratos/btop).
On top of that:

- **Watts by service, container, app, VM and process.** The power the hardware reports is shared among whoever used the CPU and the GPU. What cannot be
  pinned on anyone is shown as "no clear owner" instead of being spread around.
- **Services first.** Processes are grouped by systemd unit, Docker or Podman container, desktop app, LXC or virtual machine. `v` switches to processes.
- **GPU next to the CPU**: AMD, NVIDIA and Intel, integrated or not, with the processes using it.
- **Small**: one C++ program with no libraries to install. It uses 1 to 2% of one thread and 7 MB.

## Install

You need Linux, `make` and g++ 12 or newer (a recent clang works too).

```bash
git clone https://github.com/MundoFacu/talcotop.git
cd talcotop
make -j4
sudo make install
```

Without root: `make install PREFIX=~/.local`. To look around without measuring anything, `./build/talcotop --demo`.

**Proxmox VE.** Guests show up by number and name (`LXC 101 web`, `VM 200 firewall`), and Docker inside an LXC counts for that LXC. There is no need for a
compiler on the host: build on any Debian of the same version or older, and copy `build/talcotop` to `/usr/local/bin`.

## What it reads

Nothing is configured by hand. It looks for these sources when it starts and hides what the machine does not have.

| | Source | Notes |
|---|---|---|
| CPU watts, AMD APUs | `gpu_metrics` tables v2.1 to v2.4 and v3.0 | no root needed; also watts and temperature by core |
| CPU watts, Intel and AMD | RAPL | most distributions let only root read it, see below |
| CPU watts, others | `zenpower` | |
| AMD GPU | `amdgpu` | usage, watts, clocks, VRAM; by process through `fdinfo` |
| NVIDIA GPU | the NVML library that comes with the driver | loaded only if there is a card and it is awake |
| Intel GPU | `i915`, `xe` | usage is added up from the processes you are allowed to see |
| Fans | every `hwmon` driver: `nct6775`, `it87`, `asus_ec_sensors`, `thinkpad`, `dell_smm`... | headers with nothing plugged in stay hidden |
| Temperatures | `k10temp`, `coretemp`, NVMe, `drivetemp`, RAM, chipset, board, ARM thermal zones | impossible values from unconnected sensors are dropped |

**Boards.** Desktop boards need the driver of their sensor chip. If fans are missing, run `sudo sensors-detect` from lm-sensors and load the module it
suggests. If your board has no driver but you have a script that can read the fans, let it write `/run/<something with fan>/fans.json` every few seconds
and talcotop will pick it up:

```json
{"ts": 1767225600, "fan1_rpm": 1450, "fan1_pct": 40, "fan2_rpm": 0}
```

**Tested on:** one real machine, a mini PC with a Ryzen 5 6600H and its Radeon 660M. Intel, NVIDIA, desktop boards, laptops, ARM, two-socket servers and
virtual machines are covered by tests with simulated hardware, not by real units. If something looks wrong on yours,
[open an issue](https://github.com/MundoFacu/talcotop/issues) with the output of `talcotop --json`; check it first, it includes the names of your
machine, services and processes.

## CPU watts when only root can read them

RAPL counters have been root-only since 2020, because precise energy readings can leak secrets of other programs
([PLATYPUS](https://platypusattack.com)). talcotop says so when it finds them locked. Two ways out:

- run it with `sudo talcotop`;
- or `sudo make setcap`, which lets the installed program open files that only root can read. talcotop opens the energy counters, gives that permission up
  right away, and only then does everything else. The trade-off: from then on, any user who can run it can see those watts.

On a machine shared with people you do not trust, use the first one. AMD APUs with `gpu_metrics` need neither.

## How the watts are shared

Two kinds of numbers appear on screen, and they are not the same thing:

- **`W`** is measured by the chip or its driver.
- **`~`** is worked out by talcotop.

For each sample:

1. The CPU watts are shared by CPU time. If the chip reports watts by core, a process pinned to some cores pays for those cores.
2. The GPU watts are shared by the time each process kept the GPU busy.
3. Services are charged from their cgroup, so short-lived processes count too.
4. What the chip draws while idle is nobody's: it goes to "no clear owner".

Sharing by time is an estimate. Two processes with the same CPU time can draw different power. The total does **not** include disks, fans, the screen or the
losses of the power supply, so it is lower than what a wall meter shows.

On AMD APUs, the integrated GPU often shares its power rail with the cores. There the GPU figure is the rail minus the cores, marked with `~`.

## Keys

| | |
|---|---|
| `1` … `8` | show or hide each box |
| `v` | services or processes |
| `enter`, `esc` | on a service, its processes; on a process, details; go back |
| `◂` `▸`, `r` | sort column, reverse |
| `f` or `/` | filter |
| `e`, `space` | tree, fold a branch |
| `c`, `K` | CPU per thread or of the total, kernel threads |
| `t`, `k`, `s` | terminate, kill, pick a signal; always asks first |
| `b` `n`, `g` | network interface, next GPU |
| `+` `-`, `z` | update time, pause |
| `C`, `h`, `q` | colors, help, quit |

The mouse works too. Settings are saved in `~/.config/talcotop/config`. The interface is in English or Spanish (`--lang es`), following your locale.

![talcotop showing processes and the details of one](docs/processes.png)

## Scripts

`talcotop --json` prints one sample and quits. Readings the machine does not have are `null`.

```bash
talcotop --json | jq -r '.services | sort_by(-.watts)[:5][] | "\(.watts) W  \(.name)"'
```

## Good to know

- Without root you see GPU usage only for your own processes, except on NVIDIA. That is a rule of the kernel.
- Container names need access to the Docker or Podman socket. Without it you get the short id.
- It talks to nobody: no network connections, no telemetry. The only file it writes is its settings.

## Tests

```bash
make test
```

They run talcotop against made-up machines ([tests/machines.py](tests/machines.py)), drive the interface inside a pseudo-terminal, and compare the numbers of
the machine you are on with other sources. They need Python 3 and only signal processes they start themselves. To add support for new hardware, start by
describing it there.

| | |
|---|---|
| `src/power.*` | where CPU watts come from |
| `src/gpu.*` | AMD, NVIDIA and Intel GPUs |
| `src/sensors.*` | temperatures and fans |
| `src/collect.*` | the rest of the sample, and who pays for the watts |
| `src/ui.*`, `src/term.*` | the screen |
| `src/lang.*` | translations |

## License

[MIT](LICENSE)
