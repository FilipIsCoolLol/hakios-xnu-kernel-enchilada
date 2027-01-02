/* Publish the enabled cameras where MobileGestalt looks for camera capabilities. */
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IORegistryEntry.h>

extern "C" bool hakios_enchilada_camera_publish(void);

bool
hakios_enchilada_camera_publish(void)
{
	IORegistryEntry *isp = IORegistryEntry::fromPath("/arm-io/isp", gIODTPlane);
	IORegistryEntry *parent = nullptr;

	if (isp == nullptr) {
		parent = IORegistryEntry::fromPath("/arm-io", gIODTPlane);
		if (parent == nullptr) {
			return false;
		}
		isp = OSTypeAlloc(IORegistryEntry);
		if (isp == nullptr || !isp->init()) {
			OSSafeReleaseNULL(isp);
			parent->release();
			return false;
		}
		isp->setName("isp", gIODTPlane);
	}

	uint32_t present = 1;
	bool published = isp->setProperty("camera-rear", &present, sizeof(present)) &&
	    isp->setProperty("camera-front", &present, sizeof(present));
	if (published && parent != nullptr) {
		published = isp->attachToParent(parent, gIODTPlane);
	}
	isp->release();
	OSSafeReleaseNULL(parent);
	return published;
}
