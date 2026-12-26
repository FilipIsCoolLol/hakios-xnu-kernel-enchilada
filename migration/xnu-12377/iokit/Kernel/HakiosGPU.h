/* Shared matching class: existing iOS Mesa clients match IOService "HakiosGPU". */
#ifndef HAKIOS_GPU_SERVICE_H
#define HAKIOS_GPU_SERVICE_H
#include <IOKit/IOService.h>

class HakiosGPU : public IOService
{
	OSDeclareDefaultStructors(HakiosGPU);
public:
	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE;
};
#endif
