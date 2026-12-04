// SharXOS - system monitor (all values come from live kernel structures)
#include <apps/apps.h>
#include <kernel/string.h>
#include <kernel/time.h>
#include <kernel/kernel.h>
#include <kernel/multiboot2.h>
#include <kernel/paging.h>
#include <drivers/console.h>
#include <drivers/keyboard.h>
#include <memory/heap.h>
#include <process/thread.h>
#include <process/scheduler.h>
#include <fs/vfs.h>
#include <security/access.h>

namespace {

struct PanelCell {
    const char* label;
    const char* value;
    VgaColor color;
};

static void draw_border() {
    console::write("    +");
    for (u32 panel = 0; panel < 3; panel++) {
        for (u32 i = 0; i < 36; i++) console::putc('-');
        console::putc('+');
    }
    console::write("    \n");
}

static void draw_cell(const PanelCell& cell) {
    size_t label_length = cell.label ? strlen(cell.label) : 0;
    size_t prefix_length = cell.label ? label_length + 2 : 0;
    size_t available = prefix_length < 34 ? 34 - prefix_length : 0;
    size_t value_length = strlen(cell.value);
    if (value_length > available) value_length = available;

    console::putc(' ');
    if (cell.label) {
        console::set_color(VGA_LIGHT_CYAN, VGA_BLACK);
        console::write(cell.label, label_length);
        console::write(": ");
    }
    console::set_color(cell.color, VGA_BLACK);
    console::write(cell.value, value_length);
    console::reset_color();

    size_t used = prefix_length + value_length;
    for (size_t i = used; i < 34; i++) console::putc(' ');
    console::putc(' ');
}

static void draw_row(const PanelCell& left, const PanelCell& middle,
                     const PanelCell& right) {
    console::write("    |");
    draw_cell(left);
    console::putc('|');
    draw_cell(middle);
    console::putc('|');
    draw_cell(right);
    console::write("|    \n");
}

static void draw_bar_cell(const char* label, u32 percent, VgaColor fill_color) {
    if (percent > 100) percent = 100;
    u32 filled = percent * 20 / 100;

    console::putc(' ');
    console::set_color(VGA_LIGHT_CYAN, VGA_BLACK);
    console::write(label);
    console::write(": [");
    console::set_color(fill_color, VGA_BLACK);
    for (u32 i = 0; i < filled; i++) console::putc('#');
    console::set_color(VGA_BLUE, VGA_BLACK);
    for (u32 i = filled; i < 20; i++) console::putc('.');
    console::set_color(VGA_WHITE, VGA_BLACK);
    console::putc(']');
    kprintf(" %3u%%", percent);
    size_t used = 1 + strlen(label) + 3 + 20 + 1 + 5;
    for (; used < 36; used++) console::putc(' ');
    console::reset_color();
}

static u32 cpu_load_percent(const SchedStats& stats) {
    if (stats.ticks == 0) return 0;

    u64 idle_ticks = 0;
    for (u32 i = 0; i < THREAD_MAX; i++) {
        Thread* t = thread::at(i);
        if (t && strcmp(t->name, "idle") == 0) {
            idle_ticks = t->cpu_ticks;
            break;
        }
    }
    if (idle_ticks > stats.ticks) idle_ticks = stats.ticks;
    return (u32)(((stats.ticks - idle_ticks) * 100) / stats.ticks);
}

static void read_cpu_brand(char out[49]) {
    u32 max_leaf, b, c, d;
    kstd::cpuid(0x80000000u, &max_leaf, &b, &c, &d);
    if (max_leaf < 0x80000004u) {
        strncpy(out, "IA-32 model n/a", 48);
        out[48] = 0;
        return;
    }

    for (u32 i = 0; i < 3; i++) {
        u32 a;
        kstd::cpuid(0x80000002u + i, &a, &b, &c, &d);
        memcpy(out + i * 16, &a, 4);
        memcpy(out + i * 16 + 4, &b, 4);
        memcpy(out + i * 16 + 8, &c, 4);
        memcpy(out + i * 16 + 12, &d, 4);
    }
    out[48] = 0;

    size_t first = 0;
    while (out[first] == ' ' && first < 48) first++;
    if (first) {
        size_t i = 0;
        while (first + i < 49) {
            out[i] = out[first + i];
            i++;
        }
    }
    size_t length = strlen(out);
    while (length && out[length - 1] == ' ') out[--length] = 0;
}

void draw(bool clear_screen) {
    if (clear_screen) console::clear();

    SchedStats s = scheduler::stats();
    HeapStats h = heap::stats();
    VfsStats v = vfs::stats();
    const BootInfo& boot = multiboot::info();

    u64 uptime_seconds = time::uptime_ms() / 1000;
    char cpu[49];
    char os_value[32], kernel_value[32], ram_value[32], heap_value[32];
    char vfs_value[32], uptime_value[32], scheduler_value[24];
    char right_values[10][32], task_rows[5][40];
    read_cpu_brand(cpu);

    ksnprintf(os_value, sizeof(os_value), "SharXOS %s", SHARKX_VERSION_STRING);
    ksnprintf(kernel_value, sizeof(kernel_value), "x86_32 v%s", SHARKX_VERSION_STRING);
    ksnprintf(ram_value, sizeof(ram_value), "%u MiB avail",
              boot.valid ? (u32)(boot.available_ram_bytes / (1024 * 1024)) : 0);
    ksnprintf(heap_value, sizeof(heap_value), "%u/%u KiB",
              h.used_bytes / 1024, h.total_bytes / 1024);
    ksnprintf(vfs_value, sizeof(vfs_value), "%u/%u KiB",
              v.used_bytes / 1024, v.capacity_bytes / 1024);
    ksnprintf(uptime_value, sizeof(uptime_value), "%lluh %llum %llus",
              (unsigned long long)(uptime_seconds / 3600),
              (unsigned long long)((uptime_seconds / 60) % 60),
              (unsigned long long)(uptime_seconds % 60));
    ksnprintf(scheduler_value, sizeof(scheduler_value), "RR q=%ums",
              (1000u / time::hz()) * s.quantum_ticks);

    for (u32 i = 0; i < 5; i++) {
        Thread* t = thread::at(i);
        if (t) {
            ksnprintf(task_rows[i], sizeof(task_rows[i]), "%-2u %-10s %s",
                      t->id, t->name, thread_state_name(t->state));
        } else {
            task_rows[i][0] = 0;
        }
    }

    PanelCell left[10] = {
        {"OS Name", os_value, VGA_WHITE},
        {"Kernel", kernel_value, VGA_WHITE},
        {"Arch", "IA-32 (32-bit)", VGA_WHITE},
        {"CPU", cpu, VGA_WHITE},
        {"RAM", ram_value, VGA_WHITE},
        {"Heap", heap_value, VGA_WHITE},
        {"Scheduler", scheduler_value, VGA_WHITE},
        {"RAMFS", vfs_value, VGA_WHITE},
        {"Uptime", uptime_value, VGA_WHITE},
        {"State", kernel::ready() ? "ONLINE & READY" : "BOOTING", VGA_LIGHT_GREEN}
    };
    PanelCell right[10];
    ksnprintf(right_values[0], sizeof(right_values[0]), "%s", s.running_name);
    right[0] = {"Running", right_values[0], VGA_WHITE};
    ksnprintf(right_values[1], sizeof(right_values[1]), "%u ticks", s.quantum_ticks);
    right[1] = {"Quantum", right_values[1], VGA_WHITE};
    ksnprintf(right_values[2], sizeof(right_values[2]), "%llu",
              (unsigned long long)s.ticks);
    right[2] = {"Ticks", right_values[2], VGA_WHITE};
    ksnprintf(right_values[3], sizeof(right_values[3]), "%llu",
              (unsigned long long)s.context_switches);
    right[3] = {"Switches", right_values[3], VGA_WHITE};
    ksnprintf(right_values[4], sizeof(right_values[4]), "%llu",
              (unsigned long long)s.preemptions);
    right[4] = {"Preempts", right_values[4], VGA_WHITE};
    ksnprintf(right_values[5], sizeof(right_values[5]), "%u", s.ready_count);
    right[5] = {"Ready", right_values[5], VGA_WHITE};
    ksnprintf(right_values[6], sizeof(right_values[6]), "%u/%u",
              v.file_count, VFS_MAX_FILES);
    right[6] = {"Files", right_values[6], VGA_WHITE};
    ksnprintf(right_values[7], sizeof(right_values[7]), "%u/%u",
              v.read_ops, v.write_ops);
    right[7] = {"VFS R/W", right_values[7], VGA_WHITE};
    ksnprintf(right_values[8], sizeof(right_values[8]), "%u/%u",
              h.alloc_count, h.free_count);
    right[8] = {"Heap A/F", right_values[8], VGA_WHITE};
    ksnprintf(right_values[9], sizeof(right_values[9]), "%u", paging::mapped_mb());
    right[9] = {"Paging MiB", right_values[9], VGA_WHITE};

    draw_border();
    draw_row({nullptr, "SYSTEM INFORMATION", VGA_LIGHT_CYAN},
             {nullptr, "RESOURCE / THREADS", VGA_LIGHT_CYAN},
             {nullptr, "SCHEDULER / VFS", VGA_LIGHT_CYAN});
    draw_border();

    u32 heap_percent = h.total_bytes
        ? (u32)(((u64)h.used_bytes * 100) / h.total_bytes) : 0;
    u32 cpu_percent = cpu_load_percent(s);
    draw_row(left[0], {nullptr, "", VGA_WHITE}, right[0]);
    console::write("    |");
    draw_cell(left[1]);
    console::putc('|');
    draw_bar_cell("CPU", cpu_percent, VGA_LIGHT_RED);
    console::putc('|');
    draw_cell(right[1]);
    console::write("|    \n");
    console::write("    |");
    draw_cell(left[2]);
    console::putc('|');
    draw_bar_cell("HEAP", heap_percent, VGA_LIGHT_GREEN);
    console::putc('|');
    draw_cell(right[2]);
    console::write("|    \n");

    draw_row(left[3], {nullptr, "ACTIVE THREADS", VGA_LIGHT_CYAN}, right[3]);
    draw_row(left[4], {nullptr, task_rows[0], VGA_WHITE}, right[4]);
    draw_row(left[5], {nullptr, task_rows[1], VGA_WHITE}, right[5]);
    draw_row(left[6], {nullptr, task_rows[2], VGA_WHITE}, right[6]);
    draw_row(left[7], {nullptr, task_rows[3], VGA_WHITE}, right[7]);
    draw_row(left[8], {nullptr, task_rows[4], VGA_WHITE}, right[8]);
    draw_row(left[9], {nullptr, "Actual kernel threads", VGA_WHITE}, right[9]);
    draw_border();

    if (clear_screen) {
        console::set_color(VGA_DARK_GREY, VGA_BLACK);
        console::write("  Press any key to return to sharx> |");
        console::reset_color();
    }
}

} // namespace

namespace apps {

void draw_monitor_dashboard(bool clear_screen) {
    draw(clear_screen);
}

int monitor_main(int, char**) {
    for (;;) {
        draw(true);
        u64 start = time::ticks();
        bool quit = false;
        while (time::ticks() - start < time::hz()) {
            char c;
            if (keyboard::try_getchar(&c)) { quit = true; break; }
            thread::sleep_ms(50);
        }
        if (quit) break;
    }
    console::clear();
    kprintf("system monitor closed\n");
    return 0;
}

} // namespace apps
