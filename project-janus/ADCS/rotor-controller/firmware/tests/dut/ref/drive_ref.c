// Compiles the reference drive.c unchanged and exposes its live status
// block to the reference DUT adapter. Nothing here changes firmware code.
#include "../../reference/drive.c"

const volatile drive_status_t *ref_drive_live(void) { return &live; }
