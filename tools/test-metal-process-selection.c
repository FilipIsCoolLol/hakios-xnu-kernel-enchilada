#include <assert.h>
#include <stdio.h>
#include "../userland/src/metal_process_selection.h"
int main(void) {
 assert(hakios_metal_process_allowed("", "backboardd"));
 assert(!hakios_metal_process_allowed("", "Client"));
 assert(hakios_metal_process_allowed("metal_procs=Client,MobileSafari", "Client"));
 assert(hakios_metal_process_allowed("metal_procs=Client,MobileSafari", "MobileSafari"));
 assert(!hakios_metal_process_allowed("metal_procs=Client,MobileSafari", "Mobile"));
 assert(!hakios_metal_process_allowed("xmetal_all=1", "Client"));
 assert(!hakios_metal_process_allowed("metal_all=10", "Client"));
 assert(hakios_metal_process_allowed("gpu=1 metal_all=1 x=1", "Client"));
 assert(!hakios_metal_process_allowed("metal_procs=Other", 0));
 puts("PASS: opt-in Metal process selection");
}
