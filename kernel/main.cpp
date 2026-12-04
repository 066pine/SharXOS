// SharXOS - kernel entry point and boot sequence
#include <kernel/common.h>
#include <kernel/descriptors.h>
#include <kernel/multiboot2.h>
#include <kernel/time.h>
#include <kernel/shell.h>
#include <kernel/kernel.h>
#include <kernel/paging.h>
#include <kernel/string.h>
#include <drivers/console.h>
#include <drivers/vga.h>
#include <drivers/keyboard.h>
#include <drivers/serial.h>
#include <memory/heap.h>
#include <process/thread.h>
#include <process/scheduler.h>
#include <sync/mutex.h>
#include <fs/vfs.h>
#include <security/access.h>
#include <apps/apps.h>

// ---------------------------------------------------------------------------
static volatile u32 g_heartbeat = 0;
static volatile u32 g_memwatch = 0;
static volatile u32 g_idle_halts = 0;
static bool g_ready = false;
static u64 g_boot_tick = 0;

namespace kernel {
u32 heartbeat_count() { return g_heartbeat; }
u32 memwatch_samples() { return g_memwatch; }
const char* build_date() { return __DATE__; }
const char* build_time() { return __TIME__; }
const char* compiler() { return __VERSION__; }
u64 boot_tick() { return g_boot_tick; }
bool ready() { return g_ready; }
void set_ready(bool v) { g_ready = v; }
u32 idle_halts() { return g_idle_halts; }
void count_idle_halt() { g_idle_halts++; }
} // namespace kernel

// --------------------------------------------------------------- boot threads
static void heartbeat_entry(void*) {
    for (;;) {
        thread::sleep_ms(10000000);
        g_heartbeat++;
        if ((g_heartbeat % 10) == 0) {
            klog_serial("tick", "heartbeat thread alive, %u beats", g_heartbeat);
        }
    }
}

static void memwatch_entry(void*) {
    u32 peak = 0;
    for (;;) {
        thread::sleep_ms(3000);
        HeapStats s = heap::stats();
        if (s.used_bytes > peak) peak = s.used_bytes;
        g_memwatch++;
        (void)peak;
    }
}

// ---------------------------------------------------------------------- boot
static void print_panel_border() {
    console::set_color(VGA_LIGHT_CYAN, VGA_BLACK);
    console::write(" +");
    for (u32 i = 0; i < 76; i++) console::putc('-');
    console::write("+ \n");
    console::reset_color();
}

static void print_panel_blank_row() {
    console::set_color(VGA_LIGHT_CYAN, VGA_BLACK);
    console::write(" |");
    for (u32 i = 0; i < 76; i++) console::putc(' ');
    console::write("| \n");
    console::reset_color();
}

static void print_panel_row(const char* label, const char* value, VgaColor color) {
    size_t value_length = strlen(value);
    size_t value_chars = value_length < 61 ? value_length : 61;
    console::write(" |  ");
    console::set_color(VGA_LIGHT_CYAN, VGA_BLACK);
    kprintf("%-10s", label);
    console::reset_color();
    console::write(" | ");
    console::set_color(color, VGA_BLACK);
    console::write(value, value_chars);
    console::reset_color();
    for (size_t i = value_chars; i < 61; i++) console::putc(' ');
    console::write("| \n");
}

static void print_logo() {
    console::set_color(VGA_LIGHT_CYAN, VGA_BLACK);
    console::write(R"logo(                  |)logo" "\\" "\n"
                  R"logo(                  ,-,_                      | )logo" "\\" "\n"
                  R"logo(         -____    \   \         |\          |  )logo" "\\" "\n"
                  R"logo(                   \   \        | i_________|   \_______________________
                    \   \    --'--'                                    /
              -=#    \   '-'`                                __o_ __   /
                      \                            /                  /
            -=##       |   ,.--,,                ,/    ,. -(((  _____/
                       |  /      \ |             |    |        /^^^^`
              -=###    |/         \|/--.  ,,,____|    |       /
                                       |/        |   /---.____)logo"
                  "\\" "\n"
                  R"logo(                __  _____  __  _____            |  /         --
                                                | /
                          --_____  ____         |/

                ███████ ██   ██  █████  ██████  ██   ██  ██████  ███████
                ██      ██   ██ ██   ██ ██   ██  ██ ██  ██    ██ ██
                ███████ ███████ ███████ ██████    ███   ██    ██ ███████
                     ██ ██   ██ ██   ██ ██   ██  ██ ██  ██    ██      ██
                ███████ ██   ██ ██   ██ ██   ██ ██   ██  ██████  ███████
)logo");
    console::reset_color();

    console::write("\n");
    print_panel_border();
    print_panel_blank_row();
    print_panel_row("SharXOS", "OPERATING SYSTEM", VGA_LIGHT_CYAN);
    print_panel_blank_row();
    print_panel_row("Release", SHARKX_VERSION_STRING, VGA_WHITE);
    print_panel_row("Platform", SHARKX_ARCH_STRING, VGA_WHITE);
    print_panel_row("Scheduler", "Round robin, quantum 5 ticks (50 ms)", VGA_WHITE);
    print_panel_row("Status", "ONLINE - kernel ready", VGA_LIGHT_GREEN);
    print_panel_blank_row();
    print_panel_border();
    console::write("\n");
}
static void boot_banner() {
    console::set_color(VGA_DARK_GREY, VGA_BLACK);
    console::write("SharXOS " SHARKX_VERSION_STRING " - " SHARKX_ARCH_STRING
                   " - monolithic kernel\n");
    console::reset_color();
}

extern "C" void kmain(u32 magic, u32 info_addr) {
    console::init();
    boot_banner();

    multiboot::parse(magic, info_addr);
    const BootInfo& bi = multiboot::info();
    if (bi.valid) {
        klog("boot", "multiboot2 handoff ok (magic=0x%x, info=0x%x)",
             magic, info_addr);
        if (bi.bootloader[0]) klog("boot", "bootloader: %s", bi.bootloader);
        kprintf("       RAM: %u MB available\n",
                (unsigned)(bi.available_ram_bytes / (1024 * 1024)));
    } else {
        klog("boot", "warning: invalid multiboot2 information");
    }

    gdt::init();
    klog("gdt", "GDT/TSS loaded: kernel CS=0x8 DS=0x10, user CS=0x1b DS=0x23");

    idt::init();
    klog("idt", "IDT loaded (256 gates), PIC remapped to 0x20-0x2f");

    heap::init();
    klog("heap", "kernel heap ready: %u KiB", heap::capacity() / 1024);

    paging::init();

    access::init();
    vfs::init();
    klog("vfs", "ramdisk mounted: %u KiB, %u slots",
         VFS_RAMDISK_BYTES / 1024, VFS_MAX_FILES);

    mutex::init();
    keyboard::init();
    scheduler::init();
    scheduler::start();

    time::init();
    idt::enable_irq(IRQ_TIMER);
    idt::enable_irq(IRQ_KEYBOARD);
    idt::enable_irq(IRQ_SERIAL);
    idt::enable_irq(IRQ_CASCADE);
    serial::enable_rx_irq();

    g_boot_tick = time::ticks();

    if (!thread::create("heartbeat", heartbeat_entry, nullptr, 8 * 1024)) {
        klog("warn", "could not create heartbeat thread");
    }
    if (!thread::create("memwatch", memwatch_entry, nullptr, 8 * 1024)) {
        klog("warn", "could not create memwatch thread");
    }
    klog("sched", "round robin scheduler online, quantum %u ticks (%u ms)",
         scheduler::stats().quantum_ticks,
         1000u / time::hz() * scheduler::stats().quantum_ticks);

    kstd::sti();

    time::sleep_ms(3000);
    console::clear();
    print_logo();
    console::set_color(VGA_LIGHT_GREEN, VGA_BLACK);
    kprintf("Kernel initialisation complete. %u threads running.\n",
            thread::count());
    console::reset_color();

    g_ready = true;
    shell::init();
    shell::loop();
}
