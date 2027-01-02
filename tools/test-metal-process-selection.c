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
 assert(hakios_metal_process_allowed("metal=1 poster_metal=1\t", "PosterBoard"));
 assert(hakios_metal_process_allowed("poster_metal=1", "CollectionsPoster"));
 assert(!hakios_metal_process_allowed("", "CollectionsPoster"));
 assert(!hakios_metal_process_allowed("poster_metal=1", "CollectionsPosterHelper"));
 assert(!hakios_metal_process_allowed("poster_metal=1 metal_all=1", "backboardd"));
 assert(!hakios_metal_process_allowed("poster_metal=1 metal_procs=Preferences", "Preferences"));
 assert(!hakios_metal_process_allowed("poster_metal=1", "PosterBoardHelper"));
 assert(!hakios_poster_metal_requested("xposter_metal=1 poster_metal=10"));
 assert(!hakios_metal_process_allowed("poster_metal=1", "Maps"));
 assert(hakios_metal_process_allowed("poster_metal=1 maps_metal=1", "Maps"));
 assert(hakios_metal_process_allowed("maps_metal=1 poster_metal=1", "com.apple.MapKit.SnapshotService"));
 assert(hakios_metal_process_allowed("poster_metal=1 maps_metal=1", "PosterBoard"));
 assert(!hakios_metal_process_allowed("poster_metal=1 maps_metal=1", "backboardd"));
 assert(!hakios_metal_process_allowed("poster_metal=1 maps_metal=1", "MapsHelper"));
 assert(!hakios_metal_process_allowed("xmaps_metal=1 maps_metal=10", "Maps"));
 assert(!hakios_maps_metal_requested("maps_metal=1", NULL));
 puts("PASS: opt-in Metal process selection");
}
