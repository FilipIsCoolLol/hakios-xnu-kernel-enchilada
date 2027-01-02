/*
 * mg_test: what MobileGestalt says about this device (the answers Darwin builds its idea of the
 * hardware from).   usage: mg_test [KEY...]
 * A key may also be one of the obfuscated names programs ask by; "MGGetProductType" gives the number
 * MGGetProductType() returns (what programs tell the models apart by).
 */
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern CFTypeRef MGCopyAnswer(CFStringRef key);
extern uint64_t MGGetProductType(void);

static const char *const keys[] = {
	"DeviceClass", "DeviceClassNumber", "DeviceName", "ProductType", "HWModelStr", "ModelNumber", "ProductName",
	"marketing-name", "UserAssignedDeviceName", "ComputerName", "SerialNumber", "UniqueDeviceID", "HasBaseband",
	"telephony", "cellular-data", "wifi", "bluetooth", "DeviceSupportsTelephonyOverUSB", "main-screen-scale",
	"main-screen-width", "main-screen-height", "main-screen-class", "ArtworkDeviceSubType", "DeviceColor", "CPUArchitecture",
	"BuildVersion", "ProductVersion", "RegionInfo", "front-facing-camera", "rear-facing-camera", "still-camera",
};

static void
camera_registry(void)
{
	io_registry_entry_t isp = IORegistryEntryFromPath(kIOMainPortDefault, "IODeviceTree:/arm-io/isp");
	CFTypeRef names = isp ? IORegistryEntryCreateCFProperty(isp, CFSTR("IORegistryEntryPropertyKeys"), NULL, 0) : NULL;
	CFStringRef cameras[] = { CFSTR("camera-front"), CFSTR("camera-rear") };
	bool array = names != NULL && CFGetTypeID(names) == CFArrayGetTypeID();

	printf("mg_test: ISP entry %s, property keys %ld\n", isp ? "visible" : "missing",
	    array ? (long)CFArrayGetCount(names) : -1L);
	for (unsigned i = 0; isp && i < sizeof(cameras) / sizeof(cameras[0]); i++) {
		CFTypeRef value = IORegistryEntryCreateCFProperty(isp, cameras[i], NULL, 0);
		uint32_t present = 0;
		char key[16];

		if (value != NULL && CFGetTypeID(value) == CFDataGetTypeID() && CFDataGetLength(value) == sizeof(present)) {
			CFDataGetBytes(value, CFRangeMake(0, sizeof(present)), (UInt8 *)&present);
		}
		CFStringGetCString(cameras[i], key, sizeof(key), kCFStringEncodingASCII);
		printf("mg_test: ISP %s = %u, listed = %d\n", key, present,
		    array && CFArrayContainsValue(names, CFRangeMake(0, CFArrayGetCount(names)), cameras[i]));
		if (value != NULL) {
			CFRelease(value);
		}
	}
	if (names != NULL) {
		CFRelease(names);
	}
	if (isp) {
		IOObjectRelease(isp);
	}
}

static void
expire_camera_cache(void)
{
	static const char *const caches[] = {
		"/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist",
		"/private/var/mobile/Library/Caches/com.apple.MobileGestalt.plist",
	};
	struct stat st;

	if (stat("/dev/hakios-camera", &st) != 0 || !S_ISCHR(st.st_mode)) {
		return;
	}
	for (unsigned i = 0; i < sizeof(caches) / sizeof(caches[0]); i++) {
		if (lstat(caches[i], &st) != 0 || !S_ISREG(st.st_mode)) {
			continue;
		}
		if (unlink(caches[i]) == 0) {
			printf("mg_test: expired the MobileGestalt cache before launchd (%u)\n", i);
		} else {
			printf("mg_test: could not expire the MobileGestalt cache (%u): %s\n", i, strerror(errno));
		}
	}
}

int
main(int argc, char **argv)
{
	int count = argc > 1 ? argc - 1 : (int)(sizeof(keys) / sizeof(keys[0]));

	for (int i = 0; i < count; i++) {
		const char *name = argc > 1 ? argv[i + 1] : keys[i];
		if (strcmp(name, "--expire-camera-cache") == 0) {
			expire_camera_cache();
			continue;
		}
		if (strcmp(name, "--camera-registry") == 0) {
			camera_registry();
			continue;
		}
		if (strcmp(name, "MGGetProductType") == 0) {
			printf("mg_test: MGGetProductType() = %#llx\n", (unsigned long long)MGGetProductType());
			continue;
		}
		CFStringRef key = CFStringCreateWithCString(NULL, name, kCFStringEncodingUTF8);
		CFTypeRef answer = MGCopyAnswer(key);
		CFStringRef text = answer ? CFCopyDescription(answer) : NULL;
		char line[256] = "(none)";

		if (text) {
			CFStringGetCString(text, line, sizeof(line), kCFStringEncodingUTF8);
			CFRelease(text);
		}
		printf("mg_test: %s = %s\n", name, line);
		if (answer) {
			CFRelease(answer);
		}
		CFRelease(key);
	}
	return 0;
}
