// Scenario runner: one scenario per process, so every run starts from a
// fresh firmware image (static storage zeroed) as after reset.
//
//   harness --list
//   harness --scenario NAME --out TRACE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../dut/dut.h"
#include "scn.h"

int main(int argc, char **argv)
{
    const char *name = NULL, *out = NULL;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--list")) {
            for (int k = 0; k < scenario_count; ++k) {
                printf("%s\t%s\n", scenarios[k].name, scenarios[k].summary);
            }
            return 0;
        } else if (!strcmp(argv[i], "--scenario") && i + 1 < argc) {
            name = argv[++i];
        } else if (!strcmp(argv[i], "--out") && i + 1 < argc) {
            out = argv[++i];
        } else {
            fprintf(stderr, "usage: %s --list | --scenario NAME --out TRACE\n", argv[0]);
            return 2;
        }
    }
    if (!name || !out) {
        fprintf(stderr, "usage: %s --list | --scenario NAME --out TRACE\n", argv[0]);
        return 2;
    }
    for (int k = 0; k < scenario_count; ++k) {
        if (!strcmp(scenarios[k].name, name)) {
            sim_trace_open(out, name, dut_name());
            sim_run(scenarios[k].run);  // does not return
        }
    }
    fprintf(stderr, "unknown scenario %s\n", name);
    return 2;
}
