#include "lang.hpp"
#include <cstdlib>
#include <map>
#include <string_view>

static const std::map<std::string_view, const char*> ES{
    {"energy", "energía"}, {"memory", "memoria"}, {"disks", "discos"}, {"network", "red"}, {"processes", "procesos"},
    {"services", "servicios"}, {"sensors", "sensores"}, {"fans and temperatures", "ventiladores y temperaturas"},
    {"up", "encendida"}, {"using the most:", "lo que más gasta:"}, {"threads", "hilos"}, {"battery", "batería"},
    {"PAUSED", "EN PAUSA"}, {"help", "ayuda"}, {"show processes", "ver procesos"}, {"show services", "ver servicios"},
    {"sort", "orden"}, {"filter", "filtrar"}, {"tree", "árbol"}, {"details", "detalle"}, {"terminate", "terminar"},
    {"signals", "señales"}, {"its processes", "sus procesos"}, {"boxes", "cajas"}, {"colors", "color"},
    {"pause", "pausa"}, {"resume", "seguir"}, {"quit", "salir"}, {"does not fit:", "no entra:"}, {"8 hides the list", "8 saca la lista"},
    {"sys", "sis"}, {"wait", "espera"}, {"power limit", "tope de W"}, {"heat limit", "tope de °C"}, {"load", "carga"},
    {"pressure", "presión"}, {"disk", "disco"}, {"session", "sesión"}, {"avg", "prom"}, {"max", "máx"},
    {"other", "resto"}, {"chip", "chip"}, {"no power readings on this machine", "esta máquina no informa watts"},
    {"CPU watts are readable by root only:", "los watts de la CPU los lee sólo root:"}, {"see `sudo make setcap` in the README", "mirá `sudo make setcap` en el README"},
    {"no GPU with counters", "sin GPU con contadores"}, {"powered off to save energy", "apagada para ahorrar"},
    {"video", "video"}, {"mem", "mem"}, {"fan", "vent."}, {"no reading", "sin dato"}, {"no rpm", "sin rpm"}, {"stopped", "parado"},
    {"old reading: check the fan service", "lectura vieja: revisá el servicio"}, {"no fans reported", "ningún ventilador informado"},
    {"used", "usada"}, {"available", "disponible"}, {"cached", "caché"}, {"free", "libre"}, {"swap", "swap"},
    {"root", "raíz"}, {"net", "red"}, {"not answering", "no responde"}, {"slow", "lento"},
    {"down", "baja"}, {"up ", "sube"}, {"peak", "pico"}, {"total", "total"}, {"no ip", "sin ip"}, {"no link", "sin enlace"},
    {"service or container", "servicio o contenedor"}, {"program", "programa"}, {"user", "usuario"}, {"type", "tipo"}, {"procs", "proc"}, {"RAM", "RAM"},
    {"container", "contenedor"}, {"service", "servicio"}, {"app", "app"}, {"system", "sistema"}, {"vm", "VM"},
    {"name", "nombre"}, {"watts", "watts"}, {"of", "de"}, {"filter:", "filtro:"}, {"sort:", "orden:"},
    {"CPU: 100% = one thread", "CPU: 100% = un hilo"}, {"CPU: 100% = whole machine", "CPU: 100% = toda la máquina"},
    {"no clear owner", "sin dueño claro"}, {"nothing matches the filter", "nada coincide con el filtro"},
    {"running", "corriendo"}, {"waiting for disk", "esperando disco"}, {"zombie", "zombi"}, {"stopped ", "frenado"}, {"idle", "ocioso"}, {"sleeping", "durmiendo"},
    {"for", "hace"}, {"of one thread", "de un hilo"}, {"disk: read", "disco: leyó"}, {"written", "escribió"}, {"parent", "padre"},
    {"show or hide each box", "mostrar u ocultar cada caja"}, {"services and containers, or processes", "servicios y contenedores, o procesos"},
    {"on a service: its processes; on a process: details", "en un servicio: sus procesos; en un proceso: detalle"},
    {"go back, or clear filter and selection", "volver, o sacar filtro y selección"}, {"move along the list", "moverse por la lista"},
    {"change the sort column; reverse it", "cambiar la columna de orden; invertirla"}, {"filter by text; clear the filter", "filtrar por texto; borrar el filtro"},
    {"tree; fold a branch", "árbol; plegar una rama"}, {"CPU per thread or of the total; kernel threads", "CPU por hilo o del total; hilos del kernel"},
    {"terminate, kill or pick a signal (asks first)", "terminar, matar o elegir señal (pide confirmar)"},
    {"previous or next network interface; next GPU", "placa de red anterior o siguiente; otra GPU"},
    {"slower or faster; pause", "más lento o más rápido; pausa"}, {"colors; quit", "colores; salir"},
    {"measured by the chip or its driver", "medidos por el chip o su driver"}, {"worked out: a share of what was measured", "calculado: una parte de lo medido"},
    {"measured watts that cannot be pinned on anyone", "watts medidos que no se pueden cargar a nadie"},
    {"not included", "no incluye"}, {"disks, fans or the power supply", "discos, ventiladores ni la fuente"},
    {"signal for", "señal para"}, {"confirm", "confirmar"}, {"Terminate", "¿Terminar"}, {"Kill", "¿Matar"}, {"Send signal", "¿Mandar señal"}, {"to", "a"},
    {"yes", "sí"}, {"no", "no"}, {"y or enter", "s o enter"}, {"n or esc", "n o esc"},
    {"pick a process: v switches to the process view", "elegí un proceso: v pasa a la vista de procesos"}, {"pick a process first with the arrows", "primero elegí un proceso con las flechas"},
    {"that process is gone", "ese proceso ya no está"}, {"signal", "señal"}, {"sent to", "mandada a"}, {"failed:", "no se pudo:"}, {"it belongs to another user", "es de otro usuario"},
    {"talcotop needs 60x16", "talcotop necesita 60x16"}, {"now:", "ahora:"},
    {"finish cleanly", "terminar bien"}, {"kill now", "matar ya"}, {"like ctrl-c", "como ctrl-c"}, {"reload or hang up", "recargar o colgar"}, {"freeze", "congelar"}, {"continue", "seguir"}, {"quit with a core dump", "salir con volcado"},
};
static bool es = false;

void set_language(const std::string& code) {
    std::string c = code;
    for (const char* v : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        if (!c.empty()) break;
        if (const char* e = getenv(v)) c = e;
    }
    es = c.compare(0, 2, "es") == 0;
}
const char* _(const char* t) {
    if (!es) return t;
    auto it = ES.find(t);
    return it == ES.end() ? t : it->second;
}
