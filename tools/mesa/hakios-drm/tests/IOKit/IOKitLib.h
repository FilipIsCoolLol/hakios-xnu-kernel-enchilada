#ifndef HAKIOS_DRM_TEST_IOKIT_H
#define HAKIOS_DRM_TEST_IOKIT_H
#include <stddef.h>
#include <stdint.h>
typedef unsigned io_connect_t;
typedef unsigned io_service_t;
typedef int kern_return_t;
typedef uint64_t mach_vm_address_t;
typedef uint64_t mach_vm_size_t;
#define kIOReturnNoMemory 1
#define kIOReturnBadArgument 2
#define kIOReturnTimeout 3
#define kIOReturnBusy 4
#define kIOReturnNotFound 5
#define kIOReturnUnsupported 6
#define kIOMapAnywhere 0
#define IOCPARM_LEN(request) (((request) >> 16) & 0x1fff)
static inline unsigned mach_task_self(void) { return 0; }
static inline void *IOServiceMatching(const char *name) { (void)name; return 0; }
static inline io_service_t IOServiceGetMatchingService(unsigned port, void *match) { (void)port; (void)match; return 1; }
static inline kern_return_t IOServiceOpen(io_service_t service, unsigned task, unsigned type, io_connect_t *connection)
{ (void)service; (void)task; (void)type; *connection = 1; return 0; }
static inline kern_return_t IOObjectRelease(io_service_t service) { (void)service; return 0; }
static inline kern_return_t IOConnectMapMemory64(io_connect_t connection, unsigned type, unsigned task,
    mach_vm_address_t *address, mach_vm_size_t *size, unsigned options)
{ (void)connection; (void)type; (void)task; (void)address; (void)size; (void)options; return 1; }
static inline kern_return_t IOConnectUnmapMemory64(io_connect_t connection, unsigned type, unsigned task, mach_vm_address_t address)
{ (void)connection; (void)type; (void)task; (void)address; return 0; }
kern_return_t IOConnectCallStructMethod(io_connect_t connection, unsigned selector, const void *input,
    size_t input_size, void *output, size_t *output_size);
#endif
