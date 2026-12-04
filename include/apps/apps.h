// SharXOS - built-in applications
#pragma once
#include <kernel/common.h>

namespace apps {
int calculator_main(int argc, char** argv);
int editor_main(int argc, char** argv);
int filemanager_main(int argc, char** argv);
int monitor_main(int argc, char** argv);
void draw_monitor_dashboard(bool clear_screen);
} // namespace apps
