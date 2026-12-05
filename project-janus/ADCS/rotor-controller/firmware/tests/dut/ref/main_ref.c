// Compiles the reference main.c unchanged, with main renamed by the build
// (-Dmain=firmware_main would also rename the symbol in system headers, so
// the rename is local to this translation unit), and exposes app_fault.
#define main firmware_main
#include "../../reference/main.c"
#undef main

int ref_app_fault(void) { return (int)app_fault; }
